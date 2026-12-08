# Revisão Adversarial — Processos (`kernel/process.hpp`) — Fase 1, Rodada 2

- **Revisor:** Subagente Adv-1 (Revisão Adversarial de `ProcessTable` / Carga ELF64 / Syscalls)
- **Alvo:** `kernel/process.hpp` (618 linhas)
- **Referências cruzadas:** `kernel/elf_validate.hpp`, `kernel/user_access.hpp`, `kernel/vmm.hpp`, `kernel/pmm.hpp`, `kernel/abi/giraos_abi_v1.h`, `kernel/spinlock.hpp`, `include/types.hpp`
- **Compilação freestanding verificada:** `g++ -std=c++20 -ffreestanding -fno-exceptions -fno-rtti -Wall -Wextra -Werror -Wconversion -Wsign-conversion -Wshadow -Wundef` -> **EXIT 0** (0 warnings em `kernel/process.hpp`, 0 chamadas a `__cxa_guard` / `__cxa_atexit` no assembly `-O2`).

---

## Sumário Executivo

| Severidade | Quantidade | Achados |
| :--- | :---: | :--- |
| **P0-CRITICO** | 2 | Falta de validação de que `summary.entry` (`e_entry`) pertence a um segmento `PT_LOAD` mapeado e executável (`PF_X`) (`L116-129, L264`); `ProcessTable::get(pid)` retorna ponteiro bruto `const Process*` para slot interno após liberar `IrqSpinGuard`, causando race condition / UAF em SMP (`L439-442`). |
| **P1-ALTO** | 4 | Colisão da pilha de usuário `[guard_va, stack_top)` com segmentos `PT_LOAD` só detectada tardiamente após alocar/copiar todo o ELF (`L155-241`); colisão de ASID após wraparound de `uint16_t` em `alloc_asid_locked()` gerando TLB aliasing em ARM64 (`L533-539`); `IrqSpinGuard` segurado durante toda a carga/cópia de ELF ($O(\text{memsz})$) com aninhamento de 3 spinlocks (`L106-276`); uso de `<stdint.h>`/`<stddef.h>` em vez de `../include/types.hpp` com risco de falha sob `-nostdinc` ou colisão LLP64/PE (`L9-10`). |
| **P2-MEDIO** | 5 | `GIRA_SYS_WRITE` trunca `a2` para `STDOUT_BUF_CAP` antes de `validate_user_range(a1, a2)`, aceitando wraparound/invasão de kernel em `a2` (`L326-331`); `copy_from_user` não rejeita processos `EXITED`/`KILLED` (`L278-288`) e `len == 0` não verifica se a página está mapeada (`L551-553`); segmento `PT_LOAD` com `seg.flags == 0` é promovido silenciosamente para `PERM_READ` (`L162-167`); ausência de destrutor em `ProcessTable` (vazamento se destruída fora de escopo estático) (`L74-76`); fallback inseguro em `alloc_pid_locked()` (`L530`) e possível retorno negativo de `clock_fn()` em `GIRA_SYS_CLOCK_MS` (`L369`). |
| **OK** | 6 | Aritmética de `PT_LOAD` (páginas, `p_vaddr` não alinhado, `filesz`/`memsz`, BSS, `p_offset`) protegida sem overflow; rollback completo sem vazamento de frames no PMM em `create_from_elf64` e `destroy_process`; `copy_from_user_locked` em 2 fases contra wraparound, endereços de kernel, páginas sem `PERM_USER`/`PERM_READ` e guarda; W^X estrito com auditoria `verify_wx_invariant`; `stdout_buf` sem buffer overflow; compilação freestanding sem warnings sob `-Wall -Wextra -Werror`. |

---

## Achados Detalhados

### 1. Integer Overflows no Carregamento de Segmentos `PT_LOAD`

#### [OK] Aritmética de páginas, `p_vaddr` não alinhado, `filesz`/`memsz`, BSS e `p_offset` sem overflow
- **Localização:** `kernel/process.hpp:169-211` (em conjunto com `kernel/elf_validate.hpp:94-108` e `kernel/user_access.hpp:14-21`)
- **Verificação:**
  - `elf_validate.hpp:94-100` garante `seg.memsz >= 1`, `seg.filesz <= seg.memsz`, `seg.memsz <= 256 MiB`, `seg.offset + seg.filesz <= elf_len`, e `validate_user_range(seg.vaddr, seg.memsz)` (`[0x10000, 0x00007FFFFFFFFFFF]`, sem wraparound).
  - Logo, em `process.hpp:169-175`, `seg_end = seg.vaddr + seg.memsz <= 0x0000800000000000ULL`, `file_end <= seg_end`, `seg_end - 1ULL` não dá underflow, e o laço `page_va += vmm::PAGE_SIZE` até `page_va == last_page` não sofre overflow.
  - Para `p_vaddr` não alinhado a página, `copy_lo = max(page_va, seg_start)`, `copy_hi = min(page_end, file_end)`, `dst_off = copy_lo - page_va < 4096` e `src_off = seg.offset + (copy_lo - seg_start)` garantem `dst_off + nbytes <= 4096` e `src_off + nbytes <= elf_len`.
  - A região BSS (`[file_end, seg_end)`) é zerada corretamente porque `pmm_->alloc_frame(true)` (`L176`) entrega frames previamente zerados via `zero_via_virt`.

---

### 2. Vazamento de Frames no PMM em Caso de OOM ou Falha

#### [OK] Rollback completo em `create_from_elf64` e limpeza em `destroy_process` / `init`
- **Localização:** `kernel/process.hpp:84-92`, `kernel/process.hpp:138-145`, `kernel/process.hpp:176-257`, `kernel/process.hpp:424-437` (e `kernel/vmm.hpp:728-768`)
- **Verificação:**
  - Em `create_from_elf64`, qualquer falha de `alloc_frame`, `phys_to_virt`, `map_page` (tanto em `PT_LOAD` quanto na pilha de usuário e na guard page), alocação de `kernel_stack_phys` ou `verify_wx_invariant` libera o frame avulso ainda não mapeado (`L184`, `L203`, `L230`) e invoca `rollback()`, que chama `slot->vmm.destroy(true)` (liberando todos os frames de dados já mapeados + todas as tabelas intermediárias + tabela raiz) e libera `kernel_stack_phys` se já alocado.
  - A página de guarda (`L236-237`) é mapeada com `paddr = 0ULL`; em `vmm.hpp:747`, `destroy_level` checa `if (frame_phys != 0ULL)` antes de chamar `free_frame`, evitando double-free ou tentativa de liberar endereço `0`.
  - `destroy_process` (`L431-435`) libera `vmm.destroy(true)` e `kernel_stack_phys` antes de resetar o slot.

#### [P2-MEDIO] Ausência de destrutor em `ProcessTable` pode vazar frames se instanciada fora de armazenamento estático
- **Localização:** `kernel/process.hpp:74-76`
- **Cenário de falha:** `ProcessTable` não define `~ProcessTable()`. Caso uma instância temporária (ex.: em suíte de testes de host ou subsistema reinicializável) saia de escopo com processos ainda ativos sem chamar `destroy_process()` ou `init(nullptr)`, todos os frames de tabelas de páginas, segmentos mapeados, pilhas de usuário e `kernel_stack_phys` permanecem permanentemente alocados no PMM.
- **Correção recomendada:** Declarar `~ProcessTable()` chamando limpeza dos slots ativos (ou documentar contrato estático/single-instance).

---

### 3. Segurança de `copy_from_user`

#### [OK] Proteção em 2 fases contra wraparound, endereços de kernel, páginas sem `PERM_USER`/`PERM_READ` e guarda
- **Localização:** `kernel/process.hpp:541-603`, `kernel/user_access.hpp:14-21`
- **Verificação:**
  - `user_access::validate_user_range(user_va, len)` rejeita `user_va < 0x10000` (null-guard), `user_va > 0x00007FFFFFFFFFFF` (espaço de kernel / não-canônico) e wraparound (`last < addr` ou `last > GIRAOS_USER_VA_MAX`).
  - A Fase 1 (`L563-578`) percorre todas as páginas de `first_page` até `last_page` verificando `p.vmm.translate(page_va, &paddr, &perms)`, rejeitando páginas não presentes, com `PERM_GUARD` ou sem `PERM_READ | PERM_USER`, e rejeitando `phys_to_virt(paddr) == nullptr` (MMIO/fora do PMM) antes de escrever qualquer byte em `dst`.
  - A Fase 2 (`L581-601`) atravessa fronteiras de página com `chunk = min(4096 - page_off, remain)` e traduz `cur_va` (que preserva `page_off` em `vmm.hpp:439`).

#### [P2-MEDIO] `GIRA_SYS_WRITE` trunca `a2` antes de validar o intervalo completo do usuário (`validate_user_range`)
- **Localização:** `kernel/process.hpp:326-331`
- **Código:**
  ```cpp
  const size_t to_write = (a2 > STDOUT_BUF_CAP)
      ? STDOUT_BUF_CAP
      : static_cast<size_t>(a2);
  if (!copy_from_user_locked(*p, a1, write_tmp, to_write)) {
      return GIRA_EFAULT;
  }
  ```
- **Cenário de ataque/falha:** Se o processo chamar `sys_write(1, valid_user_ptr, 0xFFFFFFFFFFFFFFFFULL)` (com `a1 + a2` dando wraparound ou cruzando para o espaço de kernel), o truncamento para `STDOUT_BUF_CAP` (256) na linha 326 mascara o intervalo inválido. Se os primeiros 256 bytes a partir de `a1` forem legíveis, a syscall retorna `256` em vez de `GIRA_EFAULT`.
- **Correção recomendada:** Validar `user_access::validate_user_range(a1, static_cast<size_t>(a2))` (e rejeitar `a2 > ~size_t{0}` em 32 bits) antes de truncar para `to_write`, ou documentar explicitamente a semântica de escrita parcial de no máximo `STDOUT_BUF_CAP` bytes.

#### [P2-MEDIO] `copy_from_user` aceita processos `EXITED`/`KILLED` e `len == 0` não verifica mapeamento da página
- **Localização:** `kernel/process.hpp:278-288`, `kernel/process.hpp:548-553`
- **Cenário de falha:**
  1. `copy_from_user` (`L283`) usa `find_by_pid_locked(pid)` sem verificar se `p->state` é `READY` ou `RUNNING` (ao contrário de `handle_syscall` em `L309`), permitindo leitura de memória de processos já mortos/encerrados.
  2. Quando `len == 0u` (`L551-553`), `copy_from_user_locked` retorna `true` apenas com `is_canonical_user_addr(user_va)`, sem verificar se `user_va` aponta para uma página mapeada (aceita endereço não mapeado ou guard page). Embora compatível com `write(..., 0)` em alguns UNIX, convém tornar esse contrato explícito.

---

### 4. W^X, Pilha de Usuário e Validação de `entry`

#### [P0-CRITICO] Ausência de validação de que `summary.entry` (`e_entry`) pertence a um segmento `PT_LOAD` mapeado e executável (`PF_X`)
- **Localização:** `kernel/process.hpp:116-129`, `kernel/process.hpp:264` (e `kernel/elf_validate.hpp:72`)
- **Código:**
  ```cpp
  // kernel/elf_validate.hpp:72 valida apenas intervalo canonico de usuario:
  if (!user_access::is_canonical_user_addr(e_entry)) return Err::NON_USER_ADDRESS;
  // kernel/process.hpp:264 aceita cegamente:
  slot->user_entry = summary.entry;
  ```
- **Cenário de ataque/falha:** Nem `elf_validate.hpp` nem `create_from_elf64` verificam se `e_entry` cai dentro de algum segmento `PT_LOAD` com flag `PF_X`. Um binário ELF64 malformado ou malicioso pode definir `e_entry` apontando para:
  - um endereço completamente não mapeado;
  - a página de guarda da pilha (`guard_va = 0x7FFE_B000`);
  - a própria pilha gravável de usuário (`RW`, NX);
  - um segmento `PT_LOAD` somente leitura/dados sem `PF_X`.
  `create_from_elf64` retorna `ProcErr::OK`, admitindo um processo com `user_entry` inválido/não-executável que sofrerá fault imediato no `iretq`/`eret`.
- **Correção recomendada:** Antes do passo 3 (em `summary.loads[]`) e/ou após o passo 6 (via `slot->vmm.translate(summary.entry, nullptr, &entry_perms)`), exigir que `summary.entry` pertença a um segmento `PT_LOAD` com `PF_X` e que a página correspondente esteja mapeada com `(entry_perms & (vmm::PERM_EXEC | vmm::PERM_USER)) == (vmm::PERM_EXEC | vmm::PERM_USER)` e sem `PERM_GUARD`; caso contrário, fazer rollback e retornar `ProcErr::ERR_INVALID_ELF`.

#### [P1-ALTO] Colisão da pilha de usuário (`[guard_va, stack_top)`) com segmentos `PT_LOAD` não é pré-validada
- **Localização:** `kernel/process.hpp:155-241`
- **Cenário de ataque/falha:** Os segmentos `PT_LOAD` são alocados, copiados e mapeados (`L155-212`) antes de qualquer verificação de sobreposição com a faixa reservada da pilha de usuário `[0x7FFE_B000, 0x7FFF_0000)`. Um ELF64 com um segmento em `0x7FFE_B000..0x7FFF_0000` (ou vários segmentos grandes precedendo-o) força o kernel a alocar e zerar milhares de frames sob `IrqSpinGuard` antes de falhar tardiamente em `L227`/`L236` com `ProcErr::ERR_MAP` (em vez de rejeição imediata `ProcErr::ERR_INVALID_ELF` sem tocar no PMM). Adicionalmente, não há página de guarda acima de `stack_top` (`0x7FFF_0000`), permitindo que um segmento `PT_LOAD` comece imediatamente em `stack_top`.
- **Correção recomendada:** Antes de inicializar o `VmmSpace` (após `L129`), verificar todos os `summary.loads[i]` contra `[guard_va, stack_top)` (e idealmente `[guard_va, stack_top + PAGE_SIZE)`), retornando `ProcErr::ERR_INVALID_ELF` antes de alocar qualquer frame.

#### [P2-MEDIO] Segmento `PT_LOAD` com `seg.flags == 0` é promovido silenciosamente para `PERM_READ | PERM_USER`
- **Localização:** `kernel/process.hpp:162-167`
- **Cenário de falha:** Se um ELF64 declarar um segmento `PT_LOAD` com `p_flags == 0` (sem `PF_R`, `PF_W` ou `PF_X`), `perms` assume `vmm::PERM_READ | vmm::PERM_USER`, tornando legível um segmento declarado sem permissão de leitura.
- **Correção recomendada:** Rejeitar `(seg.flags & (PF_R | PF_W | PF_X)) == 0u` como `ProcErr::ERR_INVALID_ELF` ou mapear como não-presente/guarda.

#### [OK] Política W^X estrita em todas as camadas
- **Localização:** `kernel/process.hpp:118-120`, `kernel/process.hpp:157-167`, `kernel/process.hpp:228`, `kernel/process.hpp:252-257`
- **Verificação:** `PF_W | PF_X` é rejeitado por `elf_validate.hpp:93`, revalidado em `process.hpp:157`, revalidado por `vmm::map_page`, e toda a árvore de 4 níveis passa por `slot->vmm.verify_wx_invariant(&checked, &violations)` antes do commit do processo (incluindo verificação de `PXN`/`UXN` em ARM64).

---

### 5. Race Conditions em `ProcessTable`, `Spinlock` e `stdout_buf`

#### [P0-CRITICO] `ProcessTable::get(uint32_t pid)` expõe ponteiro bruto `const Process*` fora do `IrqSpinGuard` (Use-After-Free / Data Race)
- **Localização:** `kernel/process.hpp:439-442`
- **Código:**
  ```cpp
  const Process* get(uint32_t pid) const noexcept {
      gira::IrqSpinGuard guard(lock_);
      return find_by_pid_locked(pid);
  }
  ```
- **Cenário de ataque/falha:** O `IrqSpinGuard` destrava `lock_` ao retornar da função, entregando ao chamador um ponteiro direto para `procs_[i]` sem lock nem refcount. Em ambiente SMP ou com preempção/IRQ:
  1. Outra CPU pode chamar `destroy_process(pid)` e `create_from_elf64(...)`, reutilizando o mesmo slot `procs_[i]` para outro processo — o chamador passa a ler estado (`user_entry`, `stdout_buf`, `vmm`, `pid`) de um processo completamente diferente (UAF / vazamento cross-process).
  2. Outra CPU pode executar `handle_syscall` ou `handle_user_fault` mutando `state`, `stdout_len`, `stdout_buf` e `syscalls_handled` enquanto o chamador lê os mesmos campos (data race / UB em C++20).
- **Correção recomendada:** Substituir `get()` por `bool get_snapshot(uint32_t pid, ProcessSnapshot& out) const noexcept` (cópia de campos escalares + `stdout_buf` sob `lock_`) ou manter `get_unsafe_locked` restrito a testes single-thread claramente marcados.

#### [P1-ALTO] Colisão de ASID após wraparound de `uint16_t` em `alloc_asid_locked()` (TLB aliasing em ARM64)
- **Localização:** `kernel/process.hpp:533-539`
- **Código:**
  ```cpp
  uint16_t alloc_asid_locked() noexcept {
      uint16_t cand = next_asid_++;
      if (cand == 0u) {
          cand = next_asid_++;
      }
      return cand;
  }
  ```
- **Cenário de ataque/falha:** Ao contrário de `alloc_pid_locked()` (`L520-531`), `alloc_asid_locked()` não verifica se `cand` já está atribuído a algum processo ativo em `procs_[]` nem invalida o TLB ao dar a volta. Após 65.535 criações de processos, `next_asid_` volta a `1` e atribui o mesmo ASID de um processo de longa duração (ex.: daemon/PID 1) a um processo recém-criado. Em ARM64 (`ttbr0_value(asid)` em `vmm.hpp:492`), ambos os processos compartilharão entradas de TLB, **quebrando o isolamento de memória entre processos**.
- **Correção recomendada:** Verificar unicidade de `cand` contra `procs_[0..MAX_PROCS-1]` (pulando ASIDs em uso) e emitir/sinalizar flush global de TLB (`TLBI VMALLE1IS`) sempre que `next_asid_` fizer wraparound.

#### [P1-ALTO] `IrqSpinGuard` mantido durante toda a carga de ELF (`create_from_elf64`) e aninhamento de 3 spinlocks
- **Localização:** `kernel/process.hpp:106-276`
- **Cenário de ataque/falha:** `create_from_elf64` mantém `ProcessTable::lock_` com IRQs desabilitadas do início ao fim: validação do ELF, alocação de potencialmente milhares de frames no PMM, zeragem de cada página, cópia byte a byte de até `16 * 256 MiB`, mapeamento no VMM e varredura completa `verify_wx_invariant()`. Isso bloqueia todas as syscalls/faults de outros processos e desabilita interrupções por tempo $O(\text{memsz})$, causando starvation/perda de IRQs. Além disso, impõe hierarquia de 3 locks aninhados (`ProcessTable::lock_` -> `VmmSpace::lock_` -> `PMM::lock_`), frágil contra inversão AB-BA se qualquer código externo chamar `ProcessTable` segurando `VmmSpace` ou `PMM`.
- **Correção recomendada:** Executar `elf_val::validate_elf64` (e pré-validação de `entry` e colisão de stack) antes de adquirir `lock_`, e desacoplar a carga de páginas do lock global da tabela (ex.: estado `LOADING` ou construção fora do lock antes do commit).

#### [P2-MEDIO] Fallback de `alloc_pid_locked()` sem checagem de `0`/colisão e possível retorno negativo em `GIRA_SYS_CLOCK_MS`
- **Localização:** `kernel/process.hpp:520-531`, `kernel/process.hpp:368-370`
- **Cenário de falha:**
  1. Na linha 530, se o laço de `0x10000u` tentativas esgotar (improvável com `MAX_PROCS = 16`, mas inseguro se `MAX_PROCS` crescer), `return next_pid_++;` pode devolver `0` ou um PID já ativo.
  2. Na linha 369, `return static_cast<int64_t>(clock_fn());` converte `uint64_t` sem mascarar o bit de sinal; valores com bit 63 ligado seriam interpretados pelo user-space como erro negativo (`gira_errno`).

#### [OK] `stdout_buf` protegido contra buffer overflow
- **Localização:** `kernel/process.hpp:25`, `kernel/process.hpp:62-63`, `kernel/process.hpp:298`, `kernel/process.hpp:326-334`
- **Verificação:** `to_write <= STDOUT_BUF_CAP` (256) limita a cópia em `write_tmp[STDOUT_BUF_CAP]`, e o laço `for (size_t i = 0; i < to_write && p->stdout_len < STDOUT_BUF_CAP; ++i)` impede qualquer escrita fora dos limites de `p->stdout_buf[256]`.

---

### 6. Conformidade Freestanding e `-Wall -Wextra -Werror`

#### [P1-ALTO] Inclusão direta de `<stdint.h>` e `<stddef.h>` em vez de `../include/types.hpp`
- **Localização:** `kernel/process.hpp:9-10`
- **Cenário de falha:** O kernel do GiraOS adota `../include/types.hpp` (baseado em `__UINT64_TYPE__`/`__SIZE_TYPE__`) justamente para compilar em bare-metal sob `-nostdinc` e evitar colisões de typedef entre glibc/MinGW e o kernel (conforme `include/types.hpp:5-16` e `kernel/pmm.hpp:7`). Incluir `<stdint.h>` e `<stddef.h>` antes de `pmm.hpp` quebra builds com `-nostdinc` puro e pode gerar conflito de tipo para `uint64_t`/`size_t` em alvos PE/UEFI LLP64 (`unsigned long` vs `unsigned long long`).
- **Correção recomendada:** Substituir `#include <stdint.h>` e `#include <stddef.h>` por `#include "../include/types.hpp"` (alinhando também `elf_validate.hpp`, `user_access.hpp` e `vmm.hpp`).

#### [OK] Zero warnings sob `-Wall -Wextra -Werror` e sem dependências de runtime C++
- **Localização:** `kernel/process.hpp:1-618`
- **Verificação:** Compilação testada com `g++ -std=c++20 -ffreestanding -fno-exceptions -fno-rtti -Wall -Wextra -Werror -Wconversion -Wsign-conversion -Wshadow -Wundef` resultou em **EXIT 0**; assembly `-O2` com `static constinit proc::ProcessTable` não emite `__cxa_guard_acquire`, `__cxa_atexit` nem `__stack_chk_fail`.

---

## Veredito da Rodada 2

**BLOQUEADO PARA MERGE (2 achados `P0-CRITICO` e 4 achados `P1-ALTO`).**
Correções obrigatórias antes do merge:
1. Validar que `summary.entry` pertence a um segmento `PT_LOAD` mapeado e executável (`PF_X` / `PERM_EXEC | PERM_USER`) em `create_from_elf64` (`L116-129, L264`).
2. Eliminar o retorno de ponteiro bruto desprotegido em `ProcessTable::get(pid)` (`L439-442`), substituindo por cópia/snapshot sob `lock_`.
3. Pré-validar colisão dos segmentos `PT_LOAD` com `[guard_va, stack_top)` antes de alocar frames (`L155-241`), garantir unicidade de ASID em `alloc_asid_locked()` (`L533-539`), reduzir o tempo sob `IrqSpinGuard` em `create_from_elf64` (`L106-276`) e alinhar os headers freestanding para `../include/types.hpp` (`L9-10`).
