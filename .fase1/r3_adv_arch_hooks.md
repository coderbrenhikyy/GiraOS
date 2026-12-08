# Relatório de Revisão Adversarial — Hooks Arquiteturais (`kernel_x86.cpp` e `kernel_arm64.cpp`)

- **Fase / Rodada:** Fase 1 — Rodada 3 (Subagente Adv-2)
- **Alvos auditados:** `arch/x86_64/kernel_x86.cpp` (1241 linhas) e `arch/arm64/kernel_arm64.cpp` (1171 linhas), em conjunto com `arch/x86_64/ring3_x86.hpp` e `arch/arm64/el0_arm64.hpp`
- **Escopo:** GDT de 7 entradas, `pc.tss.rsp[0]`, paridade de `SWAPGS` e integridade de pilha/registradores em x86_64; tratamento de `SVC #0` de EL0, `SPSR_EL1`, preservação de `TPIDR_EL0`/`SP_EL0` e `A64_PXN` em ARM64; conformidade freestanding e regressões de compilação.

## Resumo Executivo

| Severidade | Quantidade | Achados |
| --- | :---: | --- |
| `P0-CRITICO` | 2 | `pc.tss.rsp[0]` compartilhado com `pc.tss.ist[0]` (`pc.ist_top`) e estático entre threads em `kernel_x86.cpp` (corrupção de contexto em preempção Ring 3 e colisão com `#DF`/`#MC`); `SP_EL0` não salvo/restaurado em `gira_arm_common` e sobrescrito por `msr sp_el0, x0` nos vetores EL1 de `kernel_arm64.cpp` (vazamento de `x0` do kernel e destruição da pilha EL0) |
| `P1-ALTO` | 2 | `on_sync()` em `kernel_arm64.cpp` usa `is_valid_el0_spsr(f->spsr)` (que inclui `DAIF == 0`) em vez de `f->kind == 8` / `(f->spsr & 0x1F) == 0` para separar EL0 de EL1; `on_el0_svc0()` retorna `GIRA_OK` em `GIRA_SYS_EXIT` (sem encerrar a thread) e em `GIRA_SYS_PLEDGE` (no-op sem restrição) |
| `P2-MEDIO` | 2 | Janela de NMI/`#MC` sem tratamento paranoico de `SWAPGS` em `gira_isr_common` (`kernel_x86.cpp`); `setup_syscall_msrs()` ainda não acoplado em `load_cpu_tables()` |
| `OK` | 4 | GDT de 7 entradas (`0x08`/`0x10`/`0x1B`/`0x23`/`0x28`) alinhada com `ring3_x86.hpp`; paridade de `SWAPGS` e offsets `24(%rsp)`/`8(%rsp)` exatos no stub ISR x86_64; preservação de `TPIDR_EL0`/`TPIDRRO_EL0`, sanitização de `SPSR_EL1` e `A64_PXN`/`A64_UXN` W^X em `kernel_arm64.cpp`; conformidade freestanding e compilação limpa de `kernel_x86.cpp` + headers sob `-Wall -Wextra -Werror` |

---

## 1. Auditoria de `arch/x86_64/kernel_x86.cpp`

### [OK] ARCH-OK1: Layout da GDT de 7 entradas (`0x08`, `0x10`, `0x1B`, `0x23`, TSS `0x28`)
- **Linhas:** `arch/x86_64/kernel_x86.cpp:28`, `61`, `312`, `459-467`, `472`, `488`
- **Análise:** `PerCpu::gdt` foi expandida para `uint64_t gdt[7]` (56 bytes, `gdtr.lim = 55`). Os seletores `0x08` (Kernel CS), `0x10` (Kernel DS), `0x1B` (`make_user_data_desc()` em `gdt[3]`), `0x23` (`make_user_code_desc()` em `gdt[4]`) e `SEL_TSS = ring3_x86::SEL_TSS = 0x28` (`gdt[5..6]`) estão 100% compatíveis com `ring3_x86::compute_star_msr()` e `enter_ring3_iretq()`.

### [OK] ARCH-OK2: Paridade de `SWAPGS` e integridade de pilha/registradores em `gira_isr_common`
- **Linhas:** `arch/x86_64/kernel_x86.cpp:116-120`, `149-153`, `186-190`
- **Análise:**
  - Na entrada de `gira_isr_common`, a pilha contém `[0]=vec`, `[8]=err`, `[16]=rip`, `[24]=cs`. Logo `testb $3, 24(%rsp); jz 6f; swapgs` (linhas 117-119) verifica exatamente o RPL do `CS` interrompido.
  - Na saída, após `popq %r15..%rax` e `addq $16, %rsp`, a pilha contém `[0]=rip`, `[8]=cs`, `[16]=rflags`, `[24]=rsp`, `[32]=ss`. Logo `testb $3, 8(%rsp); jz 7f; swapgs; 7: iretq` (linhas 187-190) verifica exatamente o RPL do `CS` de retorno.
  - Nenhum GPR é modificado antes do salvamento ou após a restauração; a alteração de `RFLAGS` por `testb` é inócua pois `RFLAGS` está salvo na pilha e é restaurado pelo `iretq`. A máquina de estados de `GS_BASE` permanece consistente mesmo quando `gira_isr_dispatch` troca entre thread Ring 3 e thread Ring 0.

### [P0-CRITICO] ARCH-01: `pc.tss.rsp[0]` aponta para `pc.ist_top` (mesma pilha de `#DF`/`#MC`) e não é atualizado por thread
- **Linhas:** `arch/x86_64/kernel_x86.cpp:449`, `470-471`, `946`, `1079`
- **Descrição:** `load_cpu_tables()` configura `pc.tss.rsp[0] = reinterpret_cast<uint64_t>(pc.ist_top)` e `pc.tss.ist[0] = reinterpret_cast<uint64_t>(pc.ist_top)` com o **mesmo endereço** (`pc.ist_top`), e o escalonador nunca atualiza `pc.tss.rsp[0]` ao trocar de thread.
- **Vetor de quebra:**
  1. **Corrupção de contexto entre threads Ring 3:** Quando a thread Ring 3 `A` sofre uma IRQ de timer, a CPU empilha o quadro de exceção em `pc.tss.rsp[0]` (`pc.ist_top`) e `gira_isr_dispatch` salva `A->ctx` apontando para dentro de `pc.ist_top`. Ao escalonar a thread Ring 3 `B` na mesma CPU, a próxima IRQ/exceção de `B` faz a CPU recarregar `RSP = pc.tss.rsp[0] = pc.ist_top`, **sobrescrevendo o quadro de contexto salvo de `A`**.
  2. **Colisão com IST1 (`#DF`/`#MC`):** Se ocorrer `#DF` (vetor 8) ou `#MC` (vetor 18) enquanto Ring 0 está executando sobre `pc.ist_top`, a CPU recarrega `RSP = TSS.IST1 = pc.ist_top`, corrompendo a pilha ativa de Ring 0.
- **Recomendação:** Manter `pc.tss.ist[0]` exclusivo para `#DF`/`#MC` e atualizar `pc.tss.rsp[0]` em cada troca de contexto (`resched`) para o topo da pilha kernel dedicada da thread atual (`next->kstack_top`).

### [P2-MEDIO] ARCH-05: Janela de NMI/`#MC` sem tratamento paranoico de `SWAPGS`
- **Linhas:** `arch/x86_64/kernel_x86.cpp:116-120`, `187-190`
- **Descrição:** Se uma NMI (vetor 2) ou `#MC` (vetor 18) ocorrer entre a entrada de `gira_isr_common` (linha 116) e `swapgs` (linha 119), ou entre `swapgs` (linha 189) e `iretq` (linha 190), o `CS` empilhado pela NMI terá RPL=0 (`0x08`). O stub pulará `swapgs` e executará `incl %gs:40` / `movq %gs:0, %rbx` (linhas 136-139) com `GS_BASE` de usuário.
- **Recomendação:** Para vetores NMI/`#MC`/`#DF` em produção Ring 3, usar entrada paranoica validando `IA32_GS_BASE` (ou salvar/restaurar `GS_BASE` via `rdmsr`/`wrmsr`).

### [P2-MEDIO] ARCH-06: `setup_syscall_msrs()` ainda não invocado em `load_cpu_tables()`
- **Linhas:** `arch/x86_64/kernel_x86.cpp:457-493`
- **Descrição:** `kernel_x86.cpp` inclui `ring3_x86.hpp` e prepara a GDT compatível com `SYSCALL`/`SYSRET`, mas ainda não chama `ring3_x86::setup_syscall_msrs(lstar)` em `load_cpu_tables()`. Qualquer instrução `syscall` executada por Ring 3 antes dessa inicialização gera `#UD` (`EFER.SCE == 0`).
- **Recomendação:** Conectar o stub `LSTAR` e invocar `ring3_x86::setup_syscall_msrs()` em `load_cpu_tables()` ao ativar o despacho de syscalls em Ring 3.

---

## 2. Auditoria de `arch/arm64/kernel_arm64.cpp`

### [P0-CRITICO] ARCH-02: `SP_EL0` não é salvo/restaurado em `gira_arm_common` e é destruído por `msr sp_el0, x0` em toda exceção/IRQ de EL1
- **Linhas:** `arch/arm64/kernel_arm64.cpp:32-44` (`Frame`), `96-97` (`gira_arm_vectors`), `132-234` (`gira_arm_common`)
- **Descrição:**
  1. `Frame` e `gira_arm_common` salvam `SP_EL1` (`add x1, sp, #832; stp x30, x1, [sp, #240]` nas linhas 147-148) e `TPIDR_EL0`/`TPIDRRO_EL0` (linhas 175-178), mas **nunca salvam nem restauram `SP_EL0`**.
  2. Pior: nos vetores de EL1 (`.if gira_k < 8`, linha 97), o stub executa `msr sp_el0, x0` para usar `SP_EL0` como registrador temporário de `x0`.
- **Vetor de quebra:**
  1. Uma thread EL0 entra no kernel via `SVC #0` (`GIRA_SYS_YIELD`) ou IRQ de timer e é preemptada para uma thread de kernel EL1.
  2. A primeira IRQ de timer (ou `svc #0x22`) na thread EL1 executa `msr sp_el0, x0` (linha 97), **sobrescrevendo permanentemente o ponteiro de pilha de usuário `SP_EL0` com um valor arbitrário de `x0` do kernel**.
  3. Quando o escalonador retorna para a thread EL0 via `eret`, `SP_EL0` contém um registrador/ponteiro do kernel (vazamento de endereço do kernel + corrupção imediata da pilha de usuário no primeiro `stp`/`sub sp`). Com duas threads EL0, ambas ainda compartilham o mesmo `SP_EL0` sem isolamento.
- **Recomendação:** Adicionar campo `uint64_t sp_el0` em `Frame`, salvar `mrs x3, sp_el0` na entrada (para `gira_k >= 8`, antes de qualquer uso) e restaurar `msr sp_el0, x3` antes do `eret` (quando o destino for EL0).

### [P1-ALTO] ARCH-03: Diferenciação EL0 vs EL1 em `on_sync()` usa `is_valid_el0_spsr()` (que testa `DAIF == 0`) em vez do modo de hardware
- **Linhas:** `arch/arm64/kernel_arm64.cpp:533-538`, `arch/arm64/el0_arm64.hpp:47-49`
- **Descrição:** `on_sync()` verifica `el0_arm64::is_valid_el0_spsr(f->spsr)` na linha 534 para aceitar `SVC #0` de EL0 e `!el0_arm64::is_valid_el0_spsr(f->spsr)` na linha 537 para aceitar `svc #0x22` de EL1. Como `is_valid_el0_spsr` exige `(spsr & 0x1F) == 0 && (spsr & (0xF << 6)) == 0`, qualquer bit `DAIF` ligado em uma exceção originada em EL0 faz `is_valid_el0_spsr` retornar `false`.
- **Vetor de quebra:** Se uma thread EL0 tiver algum bit `DAIF` ativo em `SPSR_EL1` (ex.: `D` durante debug/single-step), um `SVC #0` legítimo falha em entrar em `on_el0_svc0` (caindo em `isolate_fault`/`panic`), enquanto um `svc #0x22` emitido de EL0 satisfaz `!is_valid_el0_spsr(f->spsr)` na linha 537 e invoca o caminho de yield exclusivo de EL1.
- **Recomendação:** Verificar explicitamente o vetor de exceção de hardware (`f->kind == 8` — Synchronous from Lower EL AArch64) ou `(f->spsr & el0_arm64::SPSR_MODE_MASK) == 0ULL` para distinguir EL0 de EL1, sanitizando `SPSR_EL1` dentro de `on_el0_svc0()`.

### [P1-ALTO] ARCH-04: `GIRA_SYS_EXIT` e `GIRA_SYS_PLEDGE` em `on_el0_svc0()` retornam `GIRA_OK` sem efeito real
- **Linhas:** `arch/arm64/kernel_arm64.cpp:494-531`
- **Descrição:**
  1. `GIRA_SYS_EXIT` (linha 521) apenas devolve `GIRA_OK` em `x0` e retorna ao EL0 em vez de encerrar a thread/processo; o binário mínimo de `el0_arm64.hpp` prossegue para `brk #0`/`udf #0`, disparando exceção síncrona.
  2. `GIRA_SYS_PLEDGE` (linha 522) retorna `GIRA_OK` sem aplicar qualquer restrição de capabilities/syscalls, induzindo o chamador a supor que o sandbox está ativo.
  3. `GIRA_SYS_WRITE` (linhas 508-520) valida `fd`, `len <= 4096` e `user_access::validate_user_range(ptr, len)`, mas retorna `len` sem efetuar cópia/saída segura (stub).
- **Recomendação:** Integrar `GIRA_SYS_EXIT` ao encerramento de thread/processo com `resched`, retornar `GIRA_EPERM`/`GIRA_EINVAL` (ou aplicar máscara real) em `GIRA_SYS_PLEDGE`, e documentar/implementar `copy_from_user` em `GIRA_SYS_WRITE`.

### [OK] ARCH-OK3: Preservação de `TPIDR_EL0`/`TPIDRRO_EL0`, sanitização de `SPSR_EL1` e `A64_PXN`/`A64_UXN` W^X
- **Linhas:** `arch/arm64/kernel_arm64.cpp:40-44`, `93-95`, `175-178`, `189-192`, `496`, `600-601`, `653-658`, `823-835`
- **Análise:**
  - `TPIDR_EL0` (`@816`) e `TPIDRRO_EL0` (`@824`) são salvos e restaurados intactos em `gira_arm_common` e nunca sobrescritos pelos vetores (`[T-05]`).
  - `on_el0_svc0` sanitiza `f->spsr = el0_arm64::sanitize_spsr_el0(f->spsr)` (linha 496), garantindo retorno estrito em `EL0t` com `DAIF=0`, `IL=0`, `SS=0`.
  - `A64_PXN` (bit 53) e `A64_UXN` (bit 54) estão definidos corretamente; `a64_leaf_attrs` aplica `A64_PXN | A64_UXN` por padrão em RAM/NC/Device, liberando execução em EL1 apenas para seções PE `x && !w` (com `A64_AP_RO | A64_UXN`, mantendo W^X estrito).

---

## 3. Conformidade Freestanding e Regressões de Compilação

### [OK] ARCH-OK4: Freestanding C++20 e ausência de regressões de compilação
- **Verificação realizada:**
  - Todos os `#include` de `arch/x86_64/kernel_x86.cpp` e `arch/arm64/kernel_arm64.cpp` são exclusivamente headers internos freestanding do kernel (`ring3_x86.hpp` e `el0_arm64.hpp` usam apenas `<stdint.h>` e `<stddef.h>`).
  - `g++ -std=c++20 -ffreestanding -fno-exceptions -fno-rtti -Wall -Wextra -Werror -fsyntax-only arch/x86_64/kernel_x86.cpp` compilou com **0 erros e 0 avisos (`exit=0`)**.
  - `ring3_x86.hpp` e `el0_arm64.hpp` compilados juntos sob `-nostdinc -isystem $(g++ -print-file-name=include) -ffreestanding -fno-exceptions -fno-rtti -Wall -Wextra -Werror` obtiveram **0 erros e 0 avisos (`exit=0`)**.
  - *(Nota de ambiente: o cross-compilador `aarch64-linux-gnu-g++` não está instalado nesta VM, impossibilitando compilação nativa de `kernel_arm64.cpp` com assembly AArch64; a revisão de `kernel_arm64.cpp` foi validada estaticamente e via compilação freestanding de `el0_arm64.hpp`.)*

---

## Prioridade de Correção Recomendada

1. **Bloqueante (`P0-CRITICO`):** Separar `pc.tss.rsp[0]` de `pc.tss.ist[0]` com pilha kernel por thread atualizada no `resched` (`ARCH-01`); salvar/restaurar `SP_EL0` em `Frame` no `kernel_arm64.cpp` para impedir corrupção pelo `msr sp_el0, x0` dos vetores EL1 (`ARCH-02`).
2. **Alta (`P1-ALTO`):** Usar `f->kind == 8` / `(f->spsr & 0x1F) == 0` em `on_sync()` para distinguir EL0 de EL1 (`ARCH-03`), e conectar `GIRA_SYS_EXIT`/`GIRA_SYS_PLEDGE` ao ciclo de vida e sandbox reais (`ARCH-04`).
3. **Média (`P2-MEDIO`):** Tratar janela NMI/`#MC` em `SWAPGS` (`ARCH-05`) e acoplar `setup_syscall_msrs()` em `load_cpu_tables()` (`ARCH-06`).
