# Relatório de Revisão Adversarial — VMM (`kernel/vmm.hpp`)

- **Fase / Rodada:** Fase 1 — Rodada 1 (Subagente Adv-2)
- **Alvo auditado:** `kernel/vmm.hpp` (798 linhas) + headers incluídos (`kernel/user_access.hpp`, `kernel/abi/giraos_abi_v1.h`, `kernel/spinlock.hpp`, `include/types.hpp`)
- **Escopo:** W^X, validação de endereços canônicos/faixa kernel, vazamento de frames (OOM/`destroy`/`unmap`), `phys_to_virt` nulo/UAF, conformidade freestanding e compilação `-Wall -Wextra -Werror`.

## Resumo Executivo

| Severidade | Quantidade | Achados |
| --- | :---: | --- |
| `P0-CRITICO` | 1 | Aliasing TTBR0/TTBR1 em ARM64 permitindo escalonamento de frame kernel para EL0 (`PERM_USER`) |
| `P1-ALTO` | 4 | Ausência de invalidação de TLB em `protect_page`/`unmap_page` (bypass transitório de W^X e UAF); vazamento de frame físico de páginas `PERM_GUARD` em `destroy(true)`; mutação não-atômica de `X86_US` em tabelas intermediárias + promoção silenciosa kernel→user em `protect_page`; `perms == 0` / `PERM_USER` mapeando página presente e legível |
| `P2-MEDIO` | 4 | `init()` não valida `root & ~addr_mask()`; `audit_level()` fail-open em `table_ptr == nullptr` e sem detecção de huge/block descriptors ou `X86_US` em faixa kernel; `unmap_page()` não recicla tabelas intermediárias vazias (DoS/PMM exhaustion) e ausência de destrutor RAII; `destroy_level()` vaza subárvore inteira se `table_ptr == nullptr` |
| `OK` | 3 | Rollback de OOM parcial em `map_page` (ordem reversa sem UAF); verificação de `phys_to_virt == nullptr` em todos os acessos a ponteiro de tabela; conformidade freestanding C++20 e compilação limpa sob `-Wall -Wextra -Werror` |

---

## 1. Bypass de W^X (`map_page`, `protect_page`, tabelas intermediárias e auditoria)

### [P1-ALTO] VMM-01: Ausência de invalidação de TLB em `protect_page` e `unmap_page` (bypass transitório de W^X e UAF em hardware)
- **Linhas:** `kernel/vmm.hpp:313-339` (`unmap_page`), `kernel/vmm.hpp:342-369` (`protect_page`), `kernel/vmm.hpp:97-108` (`FrameAllocator`)
- **Descrição:** `VmmSpace` modifica PTEs folha em memória sem disparar (ou oferecer hook de) invalidação de TLB (`invlpg` em x86_64; `dsb ish; tlbi vae1is; dsb ish; isb` em ARM64).
- **Vetor de quebra:**
  1. Um endereço `vaddr` é mapeado como `PERM_READ | PERM_WRITE` (`X86_RW=1, X86_NX=1` ou `A64_AP_EL0_RW, A64_UXN=1`) e acessado, populando a TLB da CPU.
  2. O loader/kernel chama `protect_page(vaddr, PERM_READ | PERM_EXEC)` (ou inversamente `RX -> RW`). A PTE na RAM passa a respeitar W^X, mas a entrada obsoleta na TLB permanece válida.
  3. Até o despejo da TLB (ou shootdown IPI em SMP), a CPU continua permitindo escrita em página marcada como executável (ou execução em página marcada como gravável), configurando bypass efetivo de W^X em hardware; analogamente, após `unmap_page`, acessos continuam atingindo o frame reciclado (UAF).
- **Recomendação:** Adicionar callback opcional `void (*invalidate_tlb)(void* ctx, uint64_t vaddr)` em `FrameAllocator` (ou contrato explícito + barreira de memória) invocado em `protect_page` e `unmap_page` após atualizar `*leaf_slot`.

### [P1-ALTO] VMM-02: Mutação não-atômica de `X86_US` em tabelas intermediárias em caso de falha e promoção silenciosa kernel→user em `protect_page`
- **Linhas:** `kernel/vmm.hpp:288-290` (`map_page`), `kernel/vmm.hpp:361` (`protect_page`), `kernel/vmm.hpp:660-675` (`walk_to_leaf_slot`)
- **Descrição:**
  1. Em `protect_page(vaddr, new_perms)` com `PERM_USER`, `walk_to_leaf_slot(vaddr, true)` grava `X86_US` nas entradas intermediárias (PML4E/PDPTE/PDE) **antes** de verificar se a folha existe (`leaf_slot == nullptr || !is_leaf_occupied(*leaf_slot)`). Se a chamada retornar `ERR_NOT_MAPPED`, as tabelas intermediárias ficam permanentemente marcadas com `X86_US`.
  2. Em `map_page`, linhas 288-290 ligam `X86_US` em entradas pré-existentes durante a descida; se ocorrer `ERR_OOM`, `ERR_INVALID_ARG` ou `ERR_ALREADY_MAPPED` em níveis inferiores, `rollback_tables` apenas libera tabelas recém-alocadas e **não reverte** `X86_US` nas entradas pré-existentes.
  3. `protect_page` não verifica se a folha já mapeada na metade baixa (`0x10000..0x7FFFFFFFF000`) pertencia originalmente ao kernel (`PERM_USER == 0`), permitindo que uma chamada com `PERM_USER` promova silenciosamente uma página de supervisor para Ring 3 / EL0.
- **Vetor de quebra:**
  1. Kernel mapeia página de supervisor na metade inferior (`vaddr = 0x10000`, `PERM_READ | PERM_WRITE`).
  2. Chamada `protect_page(0x11000, PERM_READ | PERM_USER)` falha com `ERR_NOT_MAPPED`, mas já ativou `X86_US` em PML4E/PDPTE/PDE compartilhados com a página de supervisor.
  3. Chamada `protect_page(0x10000, PERM_READ | PERM_WRITE | PERM_USER)` retorna `Status::OK`, promovendo a página de supervisor para `PERM_USER` em x86_64 e ARM64.
- **Recomendação:** Aplicar `X86_US` somente após confirmar que o walk e a alocação foram bem-sucedidos (ou registrar entradas alteradas para rollback), e rejeitar em `protect_page` a mudança de domínio supervisor↔user (ou exigir flag explícita).

### [P1-ALTO] VMM-03: `perms == 0` ou `perms == PERM_USER` cria página presente e legível; bits desconhecidos em `perms` não são rejeitados
- **Linhas:** `kernel/vmm.hpp:87-91`, `kernel/vmm.hpp:240-242`, `kernel/vmm.hpp:357-359`, `kernel/vmm.hpp:541-555`, `kernel/vmm.hpp:567-599`
- **Descrição:** Nem `map_page` nem `protect_page` validam máscara de bits conhecidos (`~(PERM_READ | PERM_WRITE | PERM_EXEC | PERM_USER | PERM_GUARD)`) nem exigem `PERM_READ` (ou `PERM_GUARD`). Em `encode_leaf_entry`, passar `perms = 0` ou `perms = PERM_USER` (semântica `PROT_NONE`) ativa `X86_P` (x86_64) ou `A64_VALID | A64_AP_EL0_RO` (ARM64), mantendo a página **presente e legível**.
- **Vetor de quebra:** Um chamador executa `protect_page(vaddr, PERM_USER)` ou `protect_page(vaddr, 0)` tentando revogar totalmente o acesso à página (`PROT_NONE`). Em vez de gerar page fault (guarda), o hardware continua permitindo leitura de dados sensíveis (`decode_leaf_perms` retorna `PERM_READ | PERM_USER` ou `PERM_READ`).
- **Recomendação:** Rejeitar bits desconhecidos com `ERR_INVALID_ARG`; se `!(perms & (PERM_READ | PERM_WRITE | PERM_EXEC | PERM_GUARD))`, ou mapear como página não-presente/guarda ou rejeitar explicitamente com `ERR_INVALID_ARG`.

### [P2-MEDIO] VMM-04: `audit_level()` é fail-open em `table_ptr == nullptr` e não detecta huge pages/block descriptors nem `X86_US` na faixa kernel
- **Linhas:** `kernel/vmm.hpp:490-495`, `kernel/vmm.hpp:744-795`
- **Descrição:**
  1. Em `audit_level` (linhas 748-751), se `table_ptr(table_phys)` retornar `nullptr`, a função retorna silenciosamente sem incrementar `violations`, fazendo `verify_wx_invariant()` reportar `true` (0 violações) mesmo tendo pulado uma subárvore inteira.
  2. Em x86_64, `is_table_present` (linha 492) checa apenas `X86_P` e ignora o bit 7 (`PS` — huge page 2 MiB/1 GiB); em ARM64, descritores de bloco em L1/L2 (`bits[1:0] == 0b01`) são ignorados silenciosamente.
  3. Em x86_64, `audit_level` não audita se alguma folha em `L0[256..511]` (faixa kernel) tem `X86_US == 1`.
- **Vetor de quebra:** Uma tabela corrompida ou `phys_to_virt` falho faz `verify_wx_invariant()` aprovar um espaço de endereçamento não auditado; da mesma forma, uma entrada corrompida com `PS=1` (x86_64) ou bloco L1/L2 RWX (ARM64) escapa da auditoria ou faz `audit_level` desreferenciar dados como tabela.
- **Recomendação:** Incrementar `violations` quando `table == nullptr` (fail-closed), sinalizar `X86_PS` / ARM64 block descriptors como violação, e verificar `X86_US == 0` para índices `L0 >= 256` em x86_64.

---

## 2. Endereços Não-Canônicos, Wraparound e Faixa Kernel com `PERM_USER`

### [P0-CRITICO] VMM-05: Aliasing completo entre TTBR0 (`0x0000...`) e TTBR1 (`0xFFFF...`) em ARM64 — exposição de memória do kernel para EL0
- **Linhas:** `kernel/vmm.hpp:126-140` (`level_index`, `is_canonical_addr`), `kernel/vmm.hpp:234-239` (`map_page`), `kernel/vmm.hpp:351-368` (`protect_page`), `kernel/vmm.hpp:466-469` (`ttbr0_value`)
- **Descrição:** Em ARM64 (48-bit VA, T0SZ=16/T1SZ=16), `is_canonical_addr` aceita tanto endereços de `TTBR0` (`vaddr >> 48 == 0x0000`) quanto de `TTBR1` (`vaddr >> 48 == 0xFFFF`). Contudo, `VmmSpace` possui apenas **uma** tabela raiz (`root_phys_`, exportada como `TTBR0_EL1` em `ttbr0_value()`), e `level_index(vaddr, level)` indexa exclusivamente os bits `[47:12]`, descartando os bits `[63:48]`. Consequentemente, qualquer endereço `0xFFFF_XXXX_XXXX_X000` (faixa kernel TTBR1) colide 1:1 na mesma entrada L0→L1→L2→L3 que `0x0000_XXXX_XXXX_X000` (faixa usuário TTBR0).
- **Vetor de quebra:**
  1. Em `Arch::ARM64`, o kernel mapeia uma página privilegiada em `vaddr_k = 0xFFFF000000010000ULL` (`phys_k`, `PERM_READ | PERM_WRITE`). `is_canonical_addr` aprova (`top16 == 0xFFFF`) e a PTE é gravada em `L0[0]->L1[0]->L2[0]->L3[16]` da tabela `TTBR0`.
  2. O endereço de usuário `vaddr_u = 0x0000000000010000ULL` passa em `is_canonical_addr` (`top16 == 0`) e em `user_access::is_canonical_user_addr` (`>= 0x10000 && <= 0x7FFFFFFFFFFF`).
  3. `translate(0x0000000000010000ULL)` retorna `phys_k`; `unmap_page(0x0000000000010000ULL)` desmapeia a página do kernel; e `protect_page(0x0000000000010000ULL, PERM_READ | PERM_WRITE | PERM_USER)` sobrescreve a PTE de `phys_k` com `A64_AP_EL0_RW`, **expondo o frame físico do kernel para leitura/escrita em EL0 (userspace)**.
- **Recomendação:** Em `Arch::ARM64`, ou (a) restringir `VmmSpace` de `TTBR0` para aceitar apenas `top16 == 0ULL` (rejeitando `0xFFFF...` com `ERR_NON_CANONICAL` ou `ERR_INVALID_ARG`), ou (b) manter duas raízes independentes (`root_phys_ttbr0_` e `root_phys_ttbr1_`) selecionadas pelo bit 63/bits `[63:48]` do endereço virtual.

### [OK] Validação canônica em x86_64, faixa kernel com `PERM_USER` em x86_64 e wraparound
- **Linhas:** `kernel/vmm.hpp:132-136`, `kernel/vmm.hpp:228-239`, `kernel/vmm.hpp:319-324`, `kernel/vmm.hpp:348-356`, `kernel/vmm.hpp:413`
- **Análise:** Em x86_64, `is_canonical_addr` valida corretamente bits `[63:47]` (`0` ou `0x1FFFF`), `user_access::is_canonical_user_addr` bloqueia `PERM_USER` abaixo de `0x10000` (null-guard) e acima de `0x00007FFFFFFFFFFF` (faixa kernel `0xFFFF800000000000..`), e todas as operações operam em página única alinhada a 4 KiB sem aritmética `vaddr + len` suscetível a wraparound (em `translate`, `(leaf & addr_mask()) | (vaddr & PAGE_MASK)` não sofre overflow).

---

## 3. Vazamento de Frames em OOM Parcial, `unmap_page` e `destroy()`

### [P1-ALTO] VMM-06: Vazamento de frame físico em `destroy(true)` para páginas com `PERM_GUARD`
- **Linhas:** `kernel/vmm.hpp:366-367` (`protect_page`), `kernel/vmm.hpp:504-513` (`is_leaf_guard`/`is_leaf_occupied`), `kernel/vmm.hpp:717-726` (`destroy_level`)
- **Descrição:** Em `destroy_level`, ao liberar frames de dados (`free_mapped_frames == true`), a linha 719 testa `is_leaf_present(entry)` em vez de `is_leaf_occupied(entry)`. Para páginas marcadas com `PERM_GUARD`, `X86_P == 0` (x86_64) e `A64_VALID == 0` (ARM64), portanto `is_leaf_present(entry)` retorna `false`.
- **Vetor de quebra:**
  1. Um processo mapeia uma página com frame físico `paddr = 0x200000` (`map_page(0x10000, 0x200000, PERM_READ | PERM_WRITE | PERM_USER)`).
  2. O processo/kernel converte a página em guarda via `protect_page(0x10000, PERM_GUARD | PERM_USER)`. A linha 366-367 preserva `paddr = 0x200000` na PTE de guarda e mantém `mapped_pages_ == 1`.
  3. No encerramento do processo, `destroy(true)` ignora a entrada por `is_leaf_present(entry) == false` e zera a tabela, **vazando permanentemente o frame físico `0x200000`** no PMM.
- **Recomendação:** Usar `is_leaf_occupied(entry)` na linha 719 (o guard `if (frame_phys != 0ULL)` na linha 721 já garante que páginas de guarda sem frame físico `paddr == 0` não sejam liberadas).

### [P2-MEDIO] VMM-07: `unmap_page()` nunca libera tabelas intermediárias vazias e `VmmSpace` não possui destrutor RAII
- **Linhas:** `kernel/vmm.hpp:173-178` (`VmmSpace`), `kernel/vmm.hpp:313-339` (`unmap_page`)
- **Descrição:**
  1. `unmap_page` apenas zera `*leaf_slot` e decrementa `mapped_pages_`, nunca reciclando PT/PD/PDPT que ficaram completamente vazias (`table_frames_` cresce monotonicamente até `destroy()`).
  2. `VmmSpace` não define `~VmmSpace()`, permitindo vazamento silencioso de todos os frames de tabela se um objeto sair de escopo sem chamada explícita a `destroy()`.
- **Vetor de quebra:** Um processo de longa duração realiza ciclos de `map_page`/`unmap_page` em endereços virtuais esparsos (ex.: ASLR `mmap`/`munmap` em regiões de 2 MiB ou 1 GiB distintas). Cada slot esparso retém até 3 frames de tabela (12 KiB) permanentemente até o término do processo, esgotando o PMM (DoS).
- **Recomendação:** Implementar poda bottom-up de tabelas intermediárias vazias em `unmap_page` (ou método dedicado `prune_empty_tables`) e adicionar destrutor `~VmmSpace() noexcept { destroy(false); }` (ou `static_assert`/documentação de ciclo de vida caso `constexpr` seja estritamente obrigatório).

### [P2-MEDIO] VMM-08: `destroy_level()` vaza subárvore inteira se `table_ptr(table_phys)` retornar `nullptr`
- **Linhas:** `kernel/vmm.hpp:702-730`, `kernel/vmm.hpp:732-742`
- **Descrição:** Se `table_ptr(table_phys)` retornar `nullptr` em um nível intermediário (`level < 3`), `destroy_level` libera apenas `table_phys` e retorna, deixando todos os frames filhos e frames de dados daquela subárvore permanentemente vazados, enquanto `destroy_locked` zera `table_frames_` e `mapped_pages_` sem sinalizar erro.
- **Vetor de quebra:** Falha transitória ou mapeamento inválido em `phys_to_virt` durante destruição de processo causa perda silenciosa de toda a subárvore de páginas filhas.
- **Recomendação:** Retornar `bool`/contador de erros em `destroy()` quando `table == nullptr` para permitir diagnóstico/auditoria pelo kernel.

### [OK] Rollback em OOM parcial durante `map_page`
- **Linhas:** `kernel/vmm.hpp:244-305`, `kernel/vmm.hpp:685-700`
- **Análise:** A alocação de tabelas intermediárias (níveis 0..2) registra ponteiro do slot pai e endereço físico recém-alocado em `created_slots`/`created_phys`. Em caso de OOM (`alloc_frame == 0`), desalinhamento, `phys_to_virt == nullptr`, ou `ERR_ALREADY_MAPPED`, `rollback_tables` percorre em ordem reversa (`count - 1` até `0`), zerando `*slots[idx]` no pai **antes** de liberar `phys[idx]` e decrementando `table_frames_`. Não há vazamento de frames recém-alocados nem UAF no rollback.

---

## 4. Use-After-Free e Ponteiro Inválido em `phys_to_virt` Nulo

### [P2-MEDIO] VMM-09: `init()` não valida bits superiores de `root` contra `addr_mask()`, causando truncamento em `cr3_value()`/`ttbr0_value()`
- **Linhas:** `kernel/vmm.hpp:190-198` (`init`), `kernel/vmm.hpp:460-469` (`cr3_value`/`ttbr0_value`)
- **Descrição:** Ao contrário de `map_page` (linha 265, que verifica `(next_phys & PAGE_MASK) != 0ULL || (next_phys & ~addr_mask()) != 0ULL`), `init()` verifica apenas `(root & PAGE_MASK) != 0ULL` (linha 194) e omite a checagem de bits acima da largura física suportada (`X86_ADDR_MASK` 52 bits / `A64_ADDR_MASK` 48 bits).
- **Vetor de quebra:** Se o PMM retornar um frame raiz com bits acima do bit 47 (ARM64) ou 51 (x86_64), `init()` aceita e grava o endereço bruto em `root_phys_`, mas `ttbr0_value()` / `cr3_value()` aplicam máscara truncando os bits altos, fazendo a MMU carregar um endereço físico incorreto/arbitrário como raiz das tabelas de página.
- **Recomendação:** Validar `(root & ~mask) != 0ULL` em `init()` (com `mask = (arch == Arch::X86_64) ? X86_ADDR_MASK : A64_ADDR_MASK`) e liberar `root` retornando `Status::ERR_INVALID_ARG` em caso de violação.

### [OK] Proteção contra `phys_to_virt == nullptr` e ausência de UAF em `table_ptr`
- **Linhas:** `kernel/vmm.hpp:103-107`, `kernel/vmm.hpp:199-203`, `kernel/vmm.hpp:250-254`, `kernel/vmm.hpp:271-276`, `kernel/vmm.hpp:295-299`, `kernel/vmm.hpp:384-398`, `kernel/vmm.hpp:483-488`, `kernel/vmm.hpp:663-681`, `kernel/vmm.hpp:703-704`, `kernel/vmm.hpp:748-751`
- **Análise:** `FrameAllocator::valid()` exige `phys_to_virt != nullptr`, `table_ptr()` revalida `phys == 0ULL || alloc_.phys_to_virt == nullptr`, e todos os 10 pontos de chamada verificam `nullptr` antes de qualquer desreferência. Em `destroy_level`, a tabela é zerada antes de `free_frame(table_phys)`; em `rollback_tables`, a ordem reversa garante que `*slots[idx]` seja zerado antes de o frame pai ser liberado. *(Nota secundária: `make_allocator` na linha 152 armazena ponteiro não-dono `&pmm` em `alloc.ctx`; o chamador deve garantir que `PmmT` sobreviva a `VmmSpace::destroy()`.)*

---

## 5. Conformidade Freestanding e Avisos sob `-Wall -Wextra -Werror`

### [OK] Freestanding C++20 e compilação limpa sob `-Wall -Wextra -Werror`
- **Linhas:** `kernel/vmm.hpp:1-798`
- **Verificação realizada:**
  - Includes utilizados: `<stdint.h>`, `<stddef.h>` (headers freestanding padrão fornecidos pelo compilador) e headers internos do kernel (`../include/types.hpp`, `abi/giraos_abi_v1.h`, `user_access.hpp`, `spinlock.hpp`). Zero dependência de libc/STL, zero exceções (`noexcept`), zero RTTI, zero alocação dinâmica (`new`/`delete`).
  - `g++ -std=c++20 -ffreestanding -fno-exceptions -fno-rtti -Wall -Wextra -Werror -isystem $(g++ -print-file-name=include) -nostdinc` compilou com **0 erros e 0 avisos** (`exit=0`), inclusive instanciando todas as APIs públicas e variantes de `make_allocator<PmmT>`.
  - *(Observação externa ao escopo de `vmm.hpp`: sob `-Wpedantic`, apenas `include/types.hpp:24,38` emite aviso sobre `__int128`; `kernel/vmm.hpp` em si tem 0 avisos mesmo sob `-Wpedantic -Wconversion -Wshadow`.)*

---

## Prioridade de Correção Recomendada para Rodada 2

1. **Bloqueante (`P0-CRITICO`):** Corrigir `VMM-05` (aliasing TTBR0/TTBR1 em ARM64).
2. **Alta (`P1-ALTO`):** Corrigir `VMM-06` (vazamento de frame em `PERM_GUARD` no `destroy(true)`), `VMM-02` (atomicidade de `X86_US` e bloqueio de promoção kernel→user em `protect_page`), `VMM-03` (validação estrita de máscara `perms` / `PROT_NONE`), e `VMM-01` (hook de invalidação de TLB).
3. **Média (`P2-MEDIO`):** Corrigir `VMM-09` (validação `addr_mask` em `init()`), `VMM-04` (auditoria fail-closed e detecção de `PS`/block/`X86_US` kernel), `VMM-07` (poda de tabelas vazias em `unmap_page`), e `VMM-08` (sinalização de erro em `destroy_level`).
