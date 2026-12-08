# Revisão Adversarial — Integração (`kernel/main.cpp`) — Fase 1, Rodada 3

- **Revisor:** Subagente Adv-1 (Revisão Adversarial de Integração de Boot e Produção)
- **Alvo:** `kernel/main.cpp` (518 linhas)
- **Referências cruzadas:** `kernel/kernel.hpp`, `kernel/mm.hpp`, `kernel/pmm.hpp`, `kernel/vmm.hpp`, `kernel/page_fault.hpp`, `kernel/process.hpp`, `kernel/spinlock.hpp`
- **Compilação verificada:** `g++ -std=c++20 -ffreestanding -fno-exceptions -fno-rtti -Wall -Wextra -Werror -fsyntax-only -I. -Iinclude kernel/main.cpp` -> **EXIT 0**.

---

## Sumário Executivo

| Severidade | Quantidade | Achados |
| :--- | :---: | :--- |
| **P0-CRITICO** | 2 | Fallback de coexistência `g_mm` vs `pmm::global_pmm()` grava bitmaps/refcounts do PMM sobre `g_mm.heap_base()` ANTES de `reserve_range()` (`L100-102`), corrompendo KHeap/Compositor e metadados do PMM; `kernel_verify_process_wx(pid)` usa ponteiro bruto de `g_proc_table.get(pid)` fora do lock (UAF/data race em SMP e falso positivo com `checked == 0`) (`L501-507`). |
| **P1-ALTO** | 3 | `g_pf_fixups.seal()` sela uma tabela permanentemente vazia (`count_ == 0`) antes de qualquer `register_fixup()` (`L106`); as 5 funções de produção adicionadas (`kernel_pmm`, `kernel_procs`, `kernel_pf_fixups`, `kernel_dispatch_page_fault`, `kernel_verify_process_wx`) são wrappers mortos sem declaração em `kernel/kernel.hpp` e sem nenhum chamador no repositório (`L495-507`); `kernel_dispatch_page_fault` ignora `g_proc_table.handle_user_fault()` para faults de usuário (`L498-500`). |
| **P2-MEDIO** | 3 | Retorno `bool` de `init_raw()` / `init_from_boot_info()` ignorado silenciosamente sem log serial (`L96-105`); `g_proc_table.init(&pmm::global_pmm())` não conecta `write_cb` nem `clock_ms`, deixando `GIRA_SYS_CLOCK_MS` sempre retornando `GIRA_EPERM` (`L107`); `g_mm.alloc` + `pmm` depende da premissa implícita de identity-mapping (`reinterpret_cast<uint64_t>(pmm_arena)`) (`L97`). |
| **OK** | 4 | Caminho primário (`avail > 8 MiB`) particiona `pmm_arena` a partir de `g_mm.alloc(..., PAGE_SIZE, false)` com 0 colisão física (`L90-99`); novos globais (`g_pf_fixups`, `g_proc_table`, `pmm::global_pmm()`) 100% `constinit` em `.bss` sem `__cxa_guard` e sem alocação dinâmica antes de `kheap().init()`; ordem de spinlocks segura durante boot single-core antes de `hal::threads_start()`; compilação limpa sob `-Wall -Wextra -Werror`. |

---

## Achados Detalhados

### 1. Coexistência `g_mm` (`MemoryManager`) vs. `pmm::global_pmm()`

#### [P0-CRITICO] Fallback (`L100-102`) corrompe `g_mm.heap_base()` com metadados do PMM ANTES de `reserve_range()`
- **Localização:** `kernel/main.cpp:90-105` (interagindo com `kernel/pmm.hpp:90-113` e `kernel/main.cpp:111, 120`)
- **Código:**
  ```cpp
  if (g_mm.heap_cap() > 0) {
      const uint64_t avail = g_mm.heap_cap() - g_mm.heap_used();
      const uint64_t pmm_bytes = (avail > (64ULL << 20)) ? (16ULL << 20)
                               : (avail > (8ULL << 20) ? (4ULL << 20) : 0ULL);
      void* pmm_arena = pmm_bytes ? g_mm.alloc(pmm_bytes, pmm::PAGE_SIZE, false) : nullptr;
      if (pmm_arena) {
          pmm::global_pmm().init_raw(
              reinterpret_cast<uint64_t>(pmm_arena),
              static_cast<size_t>(pmm_bytes),
              pmm_arena);
      } else if (pmm::global_pmm().init_from_boot_info(*bi)) {
          pmm::global_pmm().reserve_range(g_mm.heap_base(), g_mm.heap_cap());
      }
  }
  ```
- **Cenário de falha:** Em qualquer máquina/VM onde `4 MiB <= g_mm.heap_cap() <= 8 MiB` (faixa aceita por `g_mm.init(*bi)` em `kernel/mm.hpp:78`), tem-se `avail <= 8 MiB` -> `pmm_bytes == 0` -> `pmm_arena == nullptr`, entrando no `else if` na linha 100:
  1. `pmm::global_pmm().init_from_boot_info(*bi)` escolhe exatamente a **mesma** maior região física `[best_base, best_base + best_len)` que `g_mm.init(*bi)` acabou de reivindicar (`best_base == g_mm.heap_base()`).
  2. Dentro de `init_from_boot_info` -> `init_raw`, o PMM grava imediatamente `alloc_bitmap_`, `reserved_bitmap_` e `refcounts_` nos primeiros frames a partir de `g_mm.heap_base()` (`pmm.hpp:90-113`).
  3. Apenas na linha 101 `reserve_range(g_mm.heap_base(), g_mm.heap_cap())` marca a região inteira como reservada — tarde demais: os ponteiros internos `alloc_bitmap_`, `reserved_bitmap_` e `refcounts_` do PMM **apontam para dentro do heap livre de `g_mm`**.
  4. Logo nas linhas 111 (`g_gfx.init`) e 120 (`g_mm.alloc` para `kheap()`), `g_mm` entrega memória a partir de `g_mm.heap_base()`, **sobrescrevendo os bitmaps e `refcounts_` do PMM**.
- **Correção recomendada:** Remover o fallback `else if (init_from_boot_info)` quando `g_mm.heap_cap() > 0` (em RAM de 4–8 MiB, alocar uma fatia menor via `g_mm.alloc`, ex.: `1 MiB`, ou passar uma lista de exclusões adicionais para `init_from_boot_info` de modo que o PMM escolha uma segunda região física disjunta antes de posicionar seus metadados).

#### [P2-MEDIO] Retorno `bool` de `init_raw` / `init_from_boot_info` descartado sem diagnóstico e premissa de identity-map
- **Localização:** `kernel/main.cpp:96-105`
- **Cenário de falha:** Se `init_raw` (`L96`) ou `init_from_boot_info` (`L104`) retornar `false`, o erro é silenciosamente ignorado sem aviso na serial, e `g_proc_table.init(&pmm::global_pmm())` (`L107`) inicializa com um PMM inoperante (qualquer `create_from_elf64` falhará com `ERR_BAD_STATE`). Além disso, `L97` assume identity-mapping (`phys == reinterpret_cast<uint64_t>(pmm_arena)`), o que é válido no boot atual, mas precisa de documentação/transição explícita quando o VMM ativar paginação higher-half.

#### [OK] Caminho primário (`avail > 8 MiB`) garante 0 colisão física entre `g_mm` e `pmm::global_pmm()`
- **Localização:** `kernel/main.cpp:90-99`
- **Verificação:** Quando `avail > 8 MiB`, `g_mm.alloc(pmm_bytes, pmm::PAGE_SIZE, false)` reserva uma fatia alinhada a 4 KiB (4 MiB ou 16 MiB) avançando `g_mm.heap_offset_`, de modo que nem `g_gfx` (`L111`) nem `kheap()` (`L120-121`) sobrepõem `[pmm_arena, pmm_arena + pmm_bytes)`.

---

### 2. Ordem de Boot, `__cxa_guard` e Alocação Dinâmica

#### [P1-ALTO] `g_pf_fixups.seal()` sela uma tabela permanentemente vazia (`count_ == 0`)
- **Localização:** `kernel/main.cpp:30`, `kernel/main.cpp:106`
- **Cenário de falha:** `g_pf_fixups` nasce vazio em `.bss` (`L30`) e é selado imediatamente na linha 106 sem que **nenhum** `g_pf_fixups.register_fixup(fault_pc, fixup_pc)` tenha sido executado em todo o boot. Como `seal()` é irreversível (`page_fault.hpp:219, 241`), qualquer tentativa posterior (ex.: em `hal::threads_start` ou módulo de `copy_from_user` em assembly) de registrar pontos de fixup retornará `false`. Assim, qualquer page fault durante cópia kernel<->user jamais receberá `Action::FIXUP_KERNEL_COPY` e disparará `KERNEL_PANIC`.
- **Correção recomendada:** Registrar os fixups reais de `copy_from_user`/`copy_to_user` (ou expor um hook `arch::register_pf_fixups(g_pf_fixups)`) **antes** de chamar `g_pf_fixups.seal()`, movendo `seal()` para imediatamente antes de `hal::threads_start(*bi)` (`L305`).

#### [P2-MEDIO] `g_proc_table.init(&pmm::global_pmm())` não registra callbacks `write_cb` e `clock_ms`
- **Localização:** `kernel/main.cpp:107`
- **Cenário de falha:** Os parâmetros opcionais `write_cb`, `write_ctx` e `clock_ms` ficam `nullptr`. Com isso, `GIRA_SYS_CLOCK_MS` sempre falha com `GIRA_EPERM` (`process.hpp:352-354`) e `GIRA_SYS_WRITE` não encaminha saída ao console/serial, embora o relógio (`L71-79`) e `hal::serial_write` já estejam operacionais.
- **Correção recomendada:** Conectar o relógio monotônico de `hal::read_ticks()`/`hal::ticks_per_second()` e um callback de saída serial/console em `g_proc_table.init(...)`.

#### [OK] Novos globais 100% `constinit` sem `__cxa_guard` e sem alocação dinâmica antes de `kheap().init()`
- **Localização:** `kernel/main.cpp:20-31`, `kernel/main.cpp:88-122`
- **Verificação:** `g_mm`, `g_pf_fixups` e `g_proc_table` são declarados `constinit` em `.bss` (zero construtores estáticos, zero `__cxa_guard_acquire`). `pmm::global_pmm()` também usa `static constinit`. Nenhuma chamada a `kmalloc`/`kheap` ocorre antes da inicialização do `kheap()` na linha 121.

---

### 3. Uso Real de Símbolos em Produção (Wrappers Mortos)

#### [P1-ALTO] As 5 funções da Fase 1 em `kernel/main.cpp:495-507` são wrappers mortos (não declarados em `kernel/kernel.hpp` e sem nenhum chamador)
- **Localização:** `kernel/main.cpp:495-507` vs. `kernel/kernel.hpp:17-30`
- **Evidência:**
  - `kernel_pmm()`, `kernel_procs()`, `kernel_pf_fixups()`, `kernel_dispatch_page_fault(ctx)` e `kernel_verify_process_wx(pid)` existem apenas como definições em `kernel/main.cpp`, **sem declaração** em `kernel/kernel.hpp` e com **0 chamadores** em `kernel/`, `arch/`, `host/`, `tests/`, `include/` e `ui/`.
  - Em especial, os tratadores de exceção em `arch/x86_64/kernel_x86.cpp` e `arch/arm64/kernel_arm64.cpp` não invocam `kernel_dispatch_page_fault`.
- **Correção recomendada:** Declarar a API pública em `kernel/kernel.hpp` e conectar `kernel_dispatch_page_fault` (com roteamento real para `g_proc_table.handle_user_fault`) ao caminho de tratamento de `#PF` / Data Abort ou diagnóstico de boot/console.

#### [P1-ALTO] `kernel_dispatch_page_fault` ignora `g_proc_table.handle_user_fault()` para faults de usuário
- **Localização:** `kernel/main.cpp:498-500`
- **Código:**
  ```cpp
  pf::FaultResult kernel_dispatch_page_fault(const pf::FaultContext& ctx) {
      return pf::handle_fault(ctx, &g_pf_fixups);
  }
  ```
- **Cenário de falha:** Quando `ctx.from_user == true` e `ctx.pid != 0`, `kernel_dispatch_page_fault` não consulta `g_proc_table.handle_user_fault(ctx.pid, ctx)`. Consequentemente:
  1. Não inspeciona as PTEs do processo (`PERM_GUARD` e `NX` para `pte_is_wx_exec_on_nx`);
  2. Não transita o processo para `State::KILLED` nem grava `p->kill_reason` em `g_proc_table`.
- **Correção recomendada:** Rotear `if (ctx.from_user && ctx.pid != 0u) return g_proc_table.handle_user_fault(ctx.pid, ctx);` e manter `pf::handle_fault(ctx, &g_pf_fixups)` (estritamente lock-free) para faults de modo kernel (`!ctx.from_user`), evitando self-deadlock caso um `#PF` de kernel ocorra com `g_proc_table.lock_` segurado.

---

### 4. Regressões e Riscos de Deadlock / Spinlock

#### [P0-CRITICO] Use-After-Free / Race Condition e falso positivo de W^X em `kernel_verify_process_wx(pid)`
- **Localização:** `kernel/main.cpp:501-507` (combinado com `kernel/process.hpp:439-442` e `kernel/vmm.hpp:445-463`)
- **Código:**
  ```cpp
  bool kernel_verify_process_wx(uint32_t pid) {
      const proc::Process* p = g_proc_table.get(pid);
      if (!p) return false;
      size_t checked = 0;
      size_t violations = 0;
      return p->vmm.verify_wx_invariant(&checked, &violations) && violations == 0;
  }
  ```
- **Cenário de ataque/falha:**
  1. **UAF / Data Race em SMP:** `g_proc_table.get(pid)` libera `g_proc_table.lock_` antes de retornar `p`. Entre `L502` e `L506`, outra CPU (após `hal::threads_start(*bi)` na `L305`) pode chamar `g_proc_table.destroy_process(pid)` e `create_from_elf64(...)`, destruindo ou reutilizando `p->vmm` enquanto `L506` executa `p->vmm.verify_wx_invariant(...)`.
  2. **Falso positivo silencioso:** Em `kernel/vmm.hpp:452-462`, se `root_phys_ == 0ULL` (processo destruído concorrentemente entre `L502` e `L506`), `verify_wx_invariant` retorna `true` com `checked == 0` e `violations == 0`. Como `L506` não verifica `checked > 0`, `kernel_verify_process_wx` retorna `true` para um processo já destruído!
- **Correção recomendada:** Mover a verificação para um método `ProcessTable::verify_process_wx(uint32_t pid, size_t* out_checked = nullptr)` que execute `verify_wx_invariant` sob `g_proc_table.lock_` e exija `checked > 0 && violations == 0`.

#### [OK] Ordem de locks no boot e compilação sem regressões
- **Localização:** `kernel/main.cpp:88-107`, `kernel/main.cpp:305`
- **Verificação:** Todas as inicializações (`g_mm`, `pmm::global_pmm()`, `g_pf_fixups.seal()`, `g_proc_table.init()`) ocorrem em contexto single-core antes de `hal::threads_start(*bi)` (`L305`, que ativa preempção/SMP e registra `gira::register_irq_hooks`). `kernel/main.cpp` compila sem erros ou avisos sob `-std=c++20 -ffreestanding -fno-exceptions -fno-rtti -Wall -Wextra -Werror`.

---

## Veredito da Rodada 3

**BLOQUEADO PARA MERGE (2 achados `P0-CRITICO` e 3 achados `P1-ALTO`).**
Correções obrigatórias:
1. Eliminar a corrupção de `g_mm.heap_base()` no ramo `else if (init_from_boot_info)` em `kernel/main.cpp:100-102`.
2. Corrigir o UAF/race e falso positivo em `kernel_verify_process_wx` (`L501-507`), executando a auditoria sob o lock de `ProcessTable` e validando `checked > 0`.
3. Declarar as funções exportadas em `kernel/kernel.hpp`, rotear faults de usuário em `kernel_dispatch_page_fault` (`L498-500`) para `g_proc_table.handle_user_fault()`, e adiar `g_pf_fixups.seal()` (`L106`) para após o registro real dos fixups de exceção.
