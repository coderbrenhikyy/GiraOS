# Revisão Adversarial — `kernel/page_fault.hpp` (Fase 1, Rodada 1 — Adv-3)

- **Alvo auditado:** `kernel/page_fault.hpp` (404 linhas, commit/estado em disco verificado antes da emissão do relatório)
- **Compilação verificada:** `g++ -std=c++20 -O2 -Wall -Wextra -Werror -fno-exceptions -fno-rtti -fno-threadsafe-statics -ffreestanding -x c++ -fsyntax-only -I. kernel/page_fault.hpp` -> **EXIT 0 (0 avisos)**
- **Resumo de severidade:**
  - `P0-CRITICO`: 1 achado
  - `P1-ALTO`: 4 achados
  - `P2-MEDIO`: 4 achados
  - `OK`: 5 itens validados

---

## Resumo Executivo dos Achados

| ID | Severidade | Linhas | Componente | Resumo |
| :--- | :--- | :--- | :--- | :--- |
| PF-01 | `P0-CRITICO` | 207, 228, 239, 248, 292 | `FixupTable` / `handle_fault` | Auto-deadlock de `IrqSpinGuard` (spinlock não-recursivo) em contexto de exceção síncrona (`#PF` / Data Abort) ou NMI |
| PF-02 | `P1-ALTO` | 178–184, 369–389 | `decode_arm64_abort` / `handle_fault` | `DFSC`/`IFSC` fora de Translation/Permission (ex.: Alignment `0x21`, Access Flag `0x08..0x0B`, External Abort `0x10`/`0x14..0x17`, TLB Conflict `0x30`) decodificados como `present=false` -> disparam `demand_pager` em vez de erro fatal/proteção |
| PF-03 | `P1-ALTO` | 203–221 | `FixupTable::register_fixup` | Não valida que `fault_pc` e `fixup_pc` pertencem ao espaço de kernel, não bloqueia `fault_pc == fixup_pc`, permite sobrescrita em runtime sem `seal()` e omite `[[nodiscard]]` |
| PF-04 | `P1-ALTO` | 287–304 | `handle_fault` (Regra 2) | `FIXUP_KERNEL_COPY` aplicado sem exigir acesso de dados (`READ`/`WRITE`), ignorando `is_guard_page` (mascara kernel stack overflow) e sem restringir `fault_addr` ao espaço de usuário |
| PF-05 | `P1-ALTO` | 61–87, 270, 320–321 | `FaultStats` | Campos `uint64_t` públicos sem encapsulamento atômico (risco de data race/UB em leituras diretas) e `reset()` não-atômico intercalando com `handle_fault()` corrompe invariantes de telemetria |
| PF-06 | `P2-MEDIO` | 173–176 | `decode_arm64_abort` | `EC` desconhecido faz fallback silencioso para `from_user=false, access=READ`, podendo acionar `FixupTable` para exceções que não são Data Abort |
| PF-07 | `P2-MEDIO` | 287–315 | `handle_fault` (Regra 2) | Violações de `is_guard_page` e W^X/SMEP/PXN em modo kernel não são classificadas como `GUARD_PAGE` / `WX_VIOLATION` nem contabilizadas em `wx_violations` |
| PF-08 | `P2-MEDIO` | 331 | `handle_fault` / `user_access.hpp` | `GIRAOS_USER_VA_MAX` fixo em 47 bits (`0x00007FFFFFFFFFFFULL`) é fail-closed, mas rejeitará endereços válidos de `TTBR0_EL1` em ARM64 se `T0SZ=16` (48 bits) for adotado |
| PF-09 | `P2-MEDIO` | 8 | `abi/giraos_abi_v1.h` | Colisão de include-guard `GIRAOS_ABI_V1_H` com `include/giraos_abi_v1.h` quebra a compilação se o header público de ABI for incluído antes de `kernel/page_fault.hpp` |

---

## 1. Decodificação de `#PF` (x86_64) e `ESR_EL1` (ARM64)

### [OK] Decodificação dos bits do `#PF` x86_64 (`linhas 93–99, 118–140`)
- `PRESENT` (`1ULL << 0`), `WRITE` (`1ULL << 1`), `USER` (`1ULL << 2`), `RESERVED` (`1ULL << 3`) e `INSTR_FETCH` (`1ULL << 4`) correspondem exatamente ao Intel SDM Vol. 3A §4.7.
- A precedência `INSTR_FETCH` > `WRITE` > `READ` (linhas 130–136) está correta.

### [OK] Decodificação de `EC` e `WnR` em `ESR_EL1` ARM64 (`linhas 103–110, 154–172`)
- `EC_SHIFT = 26u`, `EC_MASK = 0x3Fu`, `EC_IABT_LOWER = 0x20u`, `EC_IABT_SAME = 0x21u`, `EC_DABT_LOWER = 0x24u`, `EC_DABT_SAME = 0x25u` e `DABT_WNR_BIT = 1ULL << 6` estão corretos conforme ARMv8-A ARM.

### [P1-ALTO] PF-02 — `DFSC`/`IFSC` não-Translation tratados como `NOT_PRESENT` em `decode_arm64_abort` (`linhas 178–184` e `369–389`)
- **Problema:** Nas linhas 178–184, apenas `0x04..0x07` (Translation fault L0..L3) e `0x0C..0x0F` (Permission fault L0..L3) são distinguidos; o ramo `else` (linhas 182–184) força `ctx.present = false` com `ctx.reserved_bit = false` para **todos os demais códigos `FSC`**.
- **Vetor de falha:**
  - Em EL0, um **Alignment Fault (`0x21`)**, **Access Flag Fault (`0x08..0x0B`)**, **Address Size Fault (`0x00..0x03`)**, **MTE Tag Check (`0x11`)** ou **Synchronous External Abort (`0x10`)** passa a ter `ctx.present == false`. Em `handle_fault()` (linha 382), o código trata isso como página ausente e chama `demand_pager(ctx, demand_pager_ctx)`. Se `demand_pager` retornar `true`, o retorno ao `ELR_EL1` entra em **loop infinito de exceção (livelock/DoS)**.
  - Erros estruturais de tradução/hardware como **External Abort on Translation Table Walk (`0x14..0x17`)** e **TLB Conflict Abort (`0x30`)** também viram `NOT_PRESENT` em vez de `KERNEL_PANIC`.
  - O bit `FnV` (bit 10 de `ESR_EL1`, *FAR not Valid*) não é checado; quando `FnV == 1`, `far_el1` é indeterminado (UNKNOWN) e não deve ser usado para classificar `NULL_GUARD` ou `KERNEL_ADDR_FROM_USER`.
- **Correção recomendada:** Tratar explicitamente os intervalos de `FSC`: `0x04..0x07` -> `present = false` (elegível a demand-paging); `0x08..0x0F`, `0x11`, `0x21` -> `present = true` (nunca acionar demand-paging de página ausente; classificar adequadamente); `0x00..0x03`, `0x10`, `0x14..0x17`, `0x30` -> marcar erro fatal/tabela (`reserved_bit = true` ou novo campo `fatal_hw_fault`). Verificar `FnV` (bit 10) antes de confiar em `far_el1`.

### [P2-MEDIO] PF-06 — Fallback silencioso para `EC` inválido em `decode_arm64_abort` (`linhas 173–176`)
- **Problema:** Quando `ec` não pertence a `{0x20, 0x21, 0x24, 0x25}`, o `else` define `ctx.from_user = false; ctx.access = AccessType::READ;`.
- **Impacto:** Se `handle_fault()` for chamado com esse contexto e `elr_el1` coincidir com uma entrada da `FixupTable`, uma exceção não relacionada a page fault pode ser desviada para `FIXUP_KERNEL_COPY`.
- **Correção recomendada:** Sinalizar erro fatal (`ctx.reserved_bit = true` ou campo explícito `valid = false`) quando `ec` não for abort válido, garantindo `Action::KERNEL_PANIC` sem consulta à `FixupTable`.

---

## 2. Segurança da Tabela de Fixup (`FixupTable`)

### [OK] Isolamento de user-space e rejeição de `PC == 0` (`linhas 204, 225, 287`)
- Falhas com `ctx.from_user == true` jamais consultam `fixups` (desviadas para a Regra 3, linha 318).
- `register_fixup` (linha 204) rejeita `fault_pc == 0ULL || fixup_pc == 0ULL` e `lookup` (linha 225) rejeita `pc == 0ULL`.

### [P0-CRITICO] PF-01 — Auto-deadlock de spinlock não-recursivo no tratador de `#PF` / Abort (`linhas 207, 228, 239, 248, 292`)
- **Problema:** `FixupTable::lookup()` (linha 228), chamada diretamente no caminho de exceção síncrona em `handle_fault()` (linha 292), adquire `gira::IrqSpinGuard guard(lock_)`, que invoca `Spinlock::lock()` (`kernel/spinlock.hpp:14–26`, não-recursivo).
- **Vetor de falha:** `IrqSpinGuard` mascara apenas IRQs assíncronas (`IF`/DAIF.I), **não** exceções síncronas (`#PF`, Data Abort) nem NMIs. Se a CPU detentora de `lock_` (em `register_fixup`, `clear`, `size` ou `lookup`) sofrer qualquer `#PF`/Abort aninhado ou NMI que acione `handle_fault()`, `lock_.lock()` entrará em **auto-deadlock permanente**, impedindo até o `KERNEL_PANIC`. Em SMP, todas as demais CPUs que sofrerem fault em Ring 0/EL1 travarão esperando `lock_`.
- **Correção recomendada:** Adotar modelo imutável pós-boot (`seal()`/`freeze()`, análogo à seção `.fixup`/`__ex_table` read-only) com `lookup()` totalmente *lock-free* (sem `Spinlock`), ou usar seqlock com leitura sem bloqueio em `lookup()` e fallback para `KERNEL_PANIC` se inconsistente.

### [P1-ALTO] PF-03 — `register_fixup` sem validação de faixa de kernel, permite `fault_pc == fixup_pc` e mutação irrestrita (`linhas 203–221`)
- **Problema:**
  1. `register_fixup(fault_pc, fixup_pc)` (linha 204) valida apenas `!= 0ULL`. Não impede o registro de um `fixup_pc` ou `fault_pc` dentro do espaço de usuário (`<= GIRAOS_USER_VA_MAX`), o que faria o kernel redirecionar `RIP`/`ELR_EL1` em **Ring 0 / EL1** para código user-space.
  2. Permite `fault_pc == fixup_pc`, gerando loop infinito de `#PF` em modo kernel.
  3. Permite sobrescrita silenciosa de entradas existentes em runtime (linhas 209–211) sem travamento (`seal()`).
  4. Falta `[[nodiscard]]` no retorno `bool` (estouro de `CAPACITY = 64u` na linha 214 pode ser ignorado silenciosamente pelo chamador).
- **Correção recomendada:** Rejeitar `fault_pc == fixup_pc` e exigir endereços estritamente fora do espaço de usuário (`fault_pc > GIRAOS_USER_VA_MAX && fixup_pc > GIRAOS_USER_VA_MAX` no target kernel, com macro/política explícita apenas se testes de host usarem endereços sintéticos); adicionar `[[nodiscard]]` e `seal()`.

### [P1-ALTO] PF-04 — `FIXUP_KERNEL_COPY` sem restrição de `AccessType`, `is_guard_page` e faixa de `fault_addr` (`linhas 287–304`)
- **Problema:** Na Regra 2 (`!ctx.from_user`), `fixups->lookup(ctx.rip_or_elr)` é aplicado incondicionalmente antes de checar:
  1. `ctx.access == AccessType::EXEC`: um *instruction fetch fault* em modo kernel nunca é causado por acesso a buffer de usuário em `copy_from_user`/`copy_to_user` e não pode ser recuperado via fixup.
  2. `is_guard_page == true`: se `copy_from_user` estourar a pilha do kernel sobre uma guard page, o handler aplicará `FIXUP_KERNEL_COPY` em vez de disparar `KERNEL_PANIC` com `FaultReason::GUARD_PAGE`.
  3. `ctx.fault_addr > GIRAOS_USER_VA_MAX`: se o fault ocorrer em um endereço de kernel (ex.: ponteiro destino `kdst` corrompido dentro do kernel durante `copy_from_user`), o fixup engolirá um bug de memória do kernel como `GIRA_EFAULT` (além de poder servir como oráculo de mapeamento de kernel caso o chamador não tenha validado o ponteiro antes).
- **Correção recomendada:** Restringir a aplicação de `FIXUP_KERNEL_COPY` a `ctx.access != AccessType::EXEC && !is_guard_page && ctx.fault_addr <= GIRAOS_USER_VA_MAX`.

---

## 3. Isolamento User-Space (`GIRAOS_USER_VA_MIN`, `GIRAOS_USER_VA_MAX`, Guard Page e W^X)

### [OK] Isolamento de Null-Guard, Kernel Space, Guard Page e W^X em modo usuário (`linhas 318–367`)
- `ctx.fault_addr < GIRAOS_USER_VA_MIN` (`0x10000ULL`, linha 318) -> `KILL_USER_PROCESS` + `NULL_GUARD` + `GIRA_EFAULT`.
- `!user_access::is_canonical_user_addr(ctx.fault_addr)` (`> 0x00007FFFFFFFFFFFULL`, linha 331) -> `KILL_USER_PROCESS` + `KERNEL_ADDR_FROM_USER` + `GIRA_EFAULT`.
- `is_guard_page` (linha 344) -> `KILL_USER_PROCESS` + `GUARD_PAGE` + `GIRA_EFAULT`, avaliado antes do `demand_pager`.
- `ctx.access == AccessType::EXEC && (ctx.present || pte_is_wx_exec_on_nx)` (linha 356) -> `KILL_USER_PROCESS` + `WX_VIOLATION` + `GIRA_EPERM`, avaliado antes do `demand_pager`.

### [P2-MEDIO] PF-07 — `is_guard_page` e violação W^X ignorados na classificação de modo kernel (`linhas 287–315`)
- **Problema:** Em modo kernel (`!ctx.from_user`), `kernel_reason` assume apenas `PROTECTION` ou `NOT_PRESENT` (linhas 288–289). Um fault em `is_guard_page` (kernel stack overflow) não reporta `FaultReason::GUARD_PAGE`, e uma tentativa de execução em página NX/user (W^X/SMEP/PXN) não reporta `FaultReason::WX_VIOLATION` nem incrementa `stats->wx_violations`.
- **Correção recomendada:** Verificar `is_guard_page` -> `FaultReason::GUARD_PAGE` e `ctx.access == AccessType::EXEC && (ctx.present || pte_is_wx_exec_on_nx)` -> `FaultReason::WX_VIOLATION` (+ `inc(stats->wx_violations)`) também na Regra 2, sempre culminando em `KERNEL_PANIC`.

### [P2-MEDIO] PF-08 — Limite `GIRAOS_USER_VA_MAX` de 47 bits em ARM64 (`linha 331`)
- **Problema:** `user_access::is_canonical_user_addr` impõe o teto de 47 bits de x86_64 (`0x00007FFFFFFFFFFFULL`). Embora seguro (*fail-closed*), se o VMM ARM64 configurar `TTBR0_EL1` com 48 bits (`T0SZ=16`, teto `0x0000FFFFFFFFFFFFULL`), endereços de usuário na metade superior de `TTBR0` serão falsamente bloqueados como `KERNEL_ADDR_FROM_USER`.
- **Correção recomendada:** Documentar explicitamente a invariante de 47 bits para ARM64 no VMM (`T0SZ=17`) ou parametrizar o limite por arquitetura.

---

## 4. Race Conditions em Telemetria e Concorrência

### [P1-ALTO] PF-05 — Data race potencial em campos públicos de `FaultStats` e corrida em `reset()` (`linhas 61–87, 270, 320–321`)
- **Problema:**
  1. Os 7 contadores em `FaultStats` (linhas 62–68) são `uint64_t` públicos comuns. O arquivo usa `__atomic_*` internamente, mas qualquer leitura direta como `pf::g_stats.total_faults` por outro módulo/teste viola o modelo de memória C++20 (data race / UB, falha sob `-fsanitize=thread`).
  2. `FaultStats::reset()` (linhas 78–86) executa 7 `__atomic_store_n(..., 0, __ATOMIC_RELAXED)` independentes. Se `reset()` executar concorrentemente com `handle_fault()` em outra CPU (que faz `inc(total_faults)` na linha 270 e `inc(user_kills)` na linha 321), o reset pode zerar `total_faults` entre os dois incrementos, deixando permanentemente `total_faults < user_kills`.
  3. `g_stats` (linha 90) não tem `alignas(64)`, sujeito a *false sharing* em SMP com variáveis globais adjacentes.
  4. Falta contador de faults resolvidos por `demand_pager` (linhas 382–389), impedindo reconciliação (`total_faults == resolved + user_kills + fixups_applied + kernel_panics`).
- **Correção recomendada:** Tornar os contadores privados (ou usar wrapper `AtomicU64` freestanding sem operador de leitura não-atômica), adicionar `alignas(64)` em `g_stats`, incluir `resolved_faults`, e documentar que `reset()` só é seguro em modo quiescente/testes (ou usar snapshot baseado em deltas monotônicos em vez de zerar em produção).

---

## 5. Conformidade Freestanding e `-Wall -Wextra -Werror`

### [OK] Headers freestanding e compilação limpa sob `-Wall -Wextra -Werror` (`linhas 1–404`)
- Inclui apenas `<stdint.h>`, `<stddef.h>` (headers freestanding C/C++ padrão) e headers internos do kernel (`../include/types.hpp`, `abi/giraos_abi_v1.h`, `user_access.hpp`, `spinlock.hpp`).
- Zero headers proibidos de libc/STL.
- Compilação validada com `g++ -std=c++20 -O2 -Wall -Wextra -Werror -fno-exceptions -fno-rtti -fno-threadsafe-statics -ffreestanding -x c++ -fsyntax-only -I. kernel/page_fault.hpp` (**0 erros, 0 avisos**), bem como sob `-Wconversion -Wshadow -Wsign-conversion -Wundef -Wcast-qual`.

### [P2-MEDIO] PF-09 — Colisão de include-guard entre `kernel/abi/giraos_abi_v1.h` e `include/giraos_abi_v1.h` (`linha 8`)
- **Problema:** `kernel/page_fault.hpp:8` inclui `"abi/giraos_abi_v1.h"` (guard `GIRAOS_ABI_V1_H`), que colide com o guard idêntico em `include/giraos_abi_v1.h`. Se uma unidade de tradução incluir `include/giraos_abi_v1.h` antes de `kernel/page_fault.hpp`, `kernel/abi/giraos_abi_v1.h` será ignorado pelo pré-processador e `GIRAOS_USER_VA_MIN`, `GIRA_EFAULT` e `GIRA_EPERM` ficarão indefinidos.
- **Correção recomendada:** Unificar os dois headers de ABI ou atribuir guards distintos (ex.: `GIRAOS_KERNEL_ABI_V1_H` em `kernel/abi/giraos_abi_v1.h`).
