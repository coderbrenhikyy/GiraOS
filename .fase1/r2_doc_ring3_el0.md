# GiraOS Elite — Fase 1, Rodada 2: Especificação e Registro Ring 3 (x86_64), EL0 (ARM64) e Ciclo de Vida de Processos

- **Fase / Rodada:** Fase 1 — Rodada 2
- **Responsável por este documento:** Subagente `Doc-1` (Documentação Ring 3 / EL0 e Processos)
- **Escopo inspecionado:** `arch/x86_64/ring3_x86.hpp`, `arch/arm64/el0_arm64.hpp`, `kernel/process.hpp`, `docs/PLANO-RING3-EL0-PRS.md`, `include/giraos_abi_v1.h`, `kernel/abi/giraos_abi_v1.h`
- **Data:** 2026-12-08
- **Regra de integridade:** Nenhuma execução bare-metal, cross-compile UEFI ou boot QEMU é declarada `PASS` neste ambiente. Itens dependentes de `clang++`, `ld.lld`, `qemu-system-x86_64`, `qemu-system-aarch64` ou `OVMF`/`AAVMF` permanecem explicitamente `PENDENTE HARDWARE/QEMU`.

## 1. Contrato de Hardware x86_64 Ring 3 (`arch/x86_64/ring3_x86.hpp`)

O header `arch/x86_64/ring3_x86.hpp` (freestanding C++20, sem libc/STL) define o contrato arquitetural de transição Ring 0 ↔ Ring 3 compatível com `iretq` e `SYSCALL`/`SYSRET` (Intel SDM Vol. 2B).

### 1.1. Layout GDT e Seletores (`linhas 14–60`)

| Índice | Seletor | Constante | DPL / RPL | Descritor (64 bits) | Papel |
|---|---|---|---|---|---|
| 0 | `0x00` | — | 0 | `0x0000000000000000` | Descritor nulo obrigatório |
| 1 | `0x08` | `SEL_KERNEL_CS` | DPL 0 / RPL 0 | Código 64-bit Ring 0 | Segmento de código do kernel |
| 2 | `0x10` | `SEL_KERNEL_DS` | DPL 0 / RPL 0 | Dados Ring 0 | Segmento de dados/pilha do kernel |
| 3 | `0x1B` (`0x18 \| 3`) | `SEL_USER_DS` | DPL 3 / RPL 3 | `0x00CFF2000000FFFF` (`make_user_data_desc()`) | Dados/pilha de usuário (`P=1, DPL=3, S=1, W=1, G=1, DB=1`) |
| 4 | `0x23` (`0x20 \| 3`) | `SEL_USER_CS` | DPL 3 / RPL 3 | `0x00AFFA000000FFFF` (`make_user_code_desc()`) | Código 64-bit de usuário (`P=1, DPL=3, S=1, E=1, R=1, G=1, L=1, D=0`) |
| 5–6 | `0x28` | `SEL_TSS` | DPL 0 / RPL 0 | Descritor de sistema 16 bytes | TSS 64-bit (`RSP0` e `IST`) |

A ordenação `User DS (0x18)` antes de `User CS (0x20)` é obrigatória para a aritmética fixa de `SYSRET` em modo de 64 bits. Ambos os descritores de usuário são verificados em tempo de compilação por `static_assert` (`linhas 59–60`).

### 1.2. MSRs de `SYSCALL` / `SYSRET` (`linhas 62–94`, `180–186`)

- **`MSR_EFER` (`0xC0000080`):** `setup_syscall_msrs()` habilita `EFER_SCE` (bit 0, habilita `SYSCALL`/`SYSRET`) e `EFER_NXE` (bit 11, habilita bit NX nas tabelas de páginas).
- **`MSR_STAR` (`0xC0000081`):** `compute_star_msr()` codifica `STAR_SYSRET_BASE = 0x0010` em `[63:48]` e `SEL_KERNEL_CS = 0x08` em `[47:32]`:
  - Na entrada por `SYSCALL`: `CS = 0x08` (`SEL_KERNEL_CS`), `SS = 0x08 + 8 = 0x10` (`SEL_KERNEL_DS`).
  - No retorno por `SYSRET` (64-bit): `SS = (0x10 + 8) | 3 = 0x1B` (`SEL_USER_DS`), `CS = (0x10 + 16) | 3 = 0x23` (`SEL_USER_CS`).
  - Todas as 4 derivacões são validadas por `static_assert` (`linhas 80–83`).
- **`MSR_LSTAR` (`0xC0000082`):** recebe `lstar_handler` (ponto de entrada em Ring 0 para `SYSCALL` 64-bit) via `setup_syscall_msrs(uint64_t lstar_handler)`.
- **`MSR_SFMASK` (`0xC0000084`):** `compute_sfmask() == 0x40700ULL` (`static_assert`, linha 94), limpando automaticamente na entrada de `SYSCALL`:
  - `TF` (bit 8 — single-step),
  - `IF` (bit 9 — desliga interrupções até a troca segura de pilha/`swapgs`),
  - `DF` (bit 10 — direção de string para frente, exigida pela ABI),
  - `AC` (bit 18 — restaura proteção SMAP na entrada do kernel).

### 1.3. `IretFrame`, Sanitização de `RFLAGS` e Entrada Bare-Metal (`linhas 101–239`)

- **`IretFrame` (`linhas 102–110`):** estrutura de 40 bytes (`rip, cs, rflags, rsp, ss`, validada por `static_assert(sizeof(IretFrame) == 40u)`).
- **`USER_RFLAGS_SAFE` e `sanitize_user_rflags()` (`linhas 113–137`):** força `IF=1` (bit 9) e bit reservado `1` (`0x202ULL`), zerando `TF` (8), `IOPL` (13:12), `NT` (14), `RF` (16), `VM` (17), `VIF` (19), `VIP` (20) e bits reservados (3, 5, 15 e `[63:22]`).
- **`build_iret_frame(entry_rip, user_rsp, out)` (`linhas 139–158`):** rejeita (retorna `false` e zera `out`) se `entry_rip` ou `user_rsp` falharem `user_access::is_canonical_user_addr()` ou se `user_rsp` não estiver alinhado a 16 bytes (`(user_rsp & 0xF) != 0`). Em caso válido, preenche `cs = SEL_USER_CS`, `ss = SEL_USER_DS` e `rflags = USER_RFLAGS_SAFE`.
- **`enter_ring3_iretq(cr3_phys, frame)` (`linhas 188–237`, protegido por `#if defined(__x86_64__) && defined(GIRAOS_BARE_METAL)`):**
  1. Sanitiza `frame.rflags` via `sanitize_user_rflags()`.
  2. Executa `cli` antes de `swapgs` (evita janela de IRQ em Ring 0 com `GS` de usuário).
  3. Troca `CR3` para `cr3_phys` se não nulo; carrega `DS`/`ES` com `SEL_USER_DS`.
  4. Empilha `ss, rsp, rflags, cs, rip`, zera todos os GPRs (`rax..r15`) para evitar vazamento de estado do kernel, executa `swapgs` e `iretq`.

### 1.4. Proteção contra CVE-2012-0217 (`linhas 96–99`)

Em CPUs Intel x86_64, executar `SYSRET` com um `RCX` (`RIP` de retorno) não-canônico dispara `#GP` **ainda em Ring 0**, mas já com o ponteiro de pilha de usuário (`RSP`) carregado, permitindo escalação de privilégio. A função `is_safe_sysret_rip(uint64_t rip)` (`linha 97`) obriga que o `RIP` de retorno satisfaça `user_access::is_canonical_user_addr(rip)` antes de qualquer `SYSRET`; caso contrário, o retorno deve ser desviado para caminho seguro (`iretq` ou encerramento do processo).

### 1.5. Gerador ELF64 Mínimo x86_64 (`linhas 263–368`)

`build_minimal_x86_elf64()` gera em memória um executável `ET_EXEC` / `EM_X86_64` (62) estritamente W^X com dois `PT_LOAD`:
- `.text` em `0x400000` (`PF_R | PF_X`, offset `0x1000`, 38 bytes): invoca `GIRA_SYS_WRITE` (`fd=1`, `buf=0x401000`, `len=16`), depois `GIRA_SYS_EXIT` (`status=0`), seguido de `ud2`.
- `.rodata` em `0x401000` (`PF_R`, offset `0x2000`, 16 bytes): `"GiraOS Ring3 OK\n"`.

## 2. Contrato de Hardware ARM64 EL0 (`arch/arm64/el0_arm64.hpp`)

O header `arch/arm64/el0_arm64.hpp` (freestanding C++20) define o contrato ARMv8-A para transição EL1 → EL0 via `ERET` e atendimento de syscalls por `SVC #0`.

### 2.1. `SPSR_EL1`, `ELR_EL1` e `SP_EL0` (`linhas 21–49`, `71–102`)

- **`SPSR_EL1`:**
  - `SPSR_EL0T_SAFE = 0x0ULL`: seleciona modo `EL0t` AArch64 (`M[4:0] = 00000`) com `DAIF[9:6] = 0000` (IRQs, FIQs, SError e Debug desmascarados no retorno).
  - `sanitize_spsr_el0(uint64_t spsr)` (`linhas 41–44`): limpa `M[4:0]`, `DAIF`, `IL` (bit 20), `SS` (bit 21) e bits reservados, preservando apenas as flags condicionais `NZCV` (`[31:28]`).
  - `is_valid_el0_spsr(uint64_t spsr)` (`linhas 47–49`): confirma `(spsr & 0x1F) == 0` e `(spsr & (0xF << 6)) == 0`.
- **`El0TrapFrame` (`linhas 71–76`):** armazena `x[31]`, `sp_el0`, `elr_el1` e `spsr_el1`.
- **`build_el0_frame(entry_pc, sp_el0, out)` (`linhas 89–102`):** valida:
  - `entry_pc` canônico de usuário (`user_access::is_canonical_user_addr`) e alinhado a 4 bytes (`(entry_pc & 3) == 0`, exigência de instrução AArch64);
  - `sp_el0` canônico de usuário e alinhado a 16 bytes (`(sp_el0 & 15) == 0`, exigência da ABI AArch64);
  - zera `x[0..30]` e inicializa `elr_el1 = entry_pc`, `sp_el0 = sp_el0`, `spsr_el1 = SPSR_EL0T_SAFE`.

### 2.2. `TTBR0_EL1` e Codificação de `ASID` (`linhas 35–37`, `51–58`)

- `encode_ttbr0(uint64_t root_phys, uint16_t asid)` valida que `root_phys != 0`, está alinhado a 4 KiB (`TTBR0_PAGE_MASK = 0xFFF`) e cabe em 48 bits de endereço físico (`TTBR0_BADDR_MASK = 0x0000FFFFFFFFF000ULL`), retornando `(asid << 48) | (root_phys & TTBR0_BADDR_MASK)` ou `0` em caso inválido.

### 2.3. ABI de `SVC #0` (`linhas 29–33`, `60–65`, `78–83`, `104–118`)

- **Detecção em `ESR_EL1`:** `is_svc0_from_el0(uint64_t esr_el1)` exige `EC == 0x15` (`ESR_EC_SVC64`, bits `[31:26]`) e `ISS.imm16 == 0` (bits `[15:0]`).
- **Convenção de registradores (compatível com Linux/GiraOS AArch64):**
  - Número da syscall: `x8` (`args.nr`)
  - Argumentos: `x0` (`a0`), `x1` (`a1`), `x2` (`a2`) — extraídos por `extract_svc_args(tf)`
  - Valor de retorno: gravado em `x0` via `set_svc_return(tf, ret)`.

### 2.4. Entrada Bare-Metal `enter_el0_eret` e ELF64 Mínimo ARM64 (`linhas 124–177`, `214–328`)

- **`enter_el0_eret(ttbr0_val, frame)` (`#if defined(__aarch64__) && defined(GIRAOS_BARE_METAL)`):** executa `dsb ish`, grava `ttbr0_el1`, `isb`, `tlbi vmalle1is`, `dsb ish`, `isb`, programa `sp_el0`, `elr_el1` e `spsr_el1` sanitizado, zera `x0..x30` e executa `eret`.
- **`build_minimal_arm64_elf64()`:** gera executável `ET_EXEC` / `EM_AARCH64` (183) com 2 `PT_LOAD` W^X:
  - `.text` em `0x400000` (`PF_R | PF_X`, offset `0x1000`, 40 bytes / 10 instruções AArch64): `mov x8, #1` (`GIRA_SYS_WRITE`), `mov x0, #1`, `movz/movk x1, 0x401000`, `mov x2, #14`, `svc #0`, `mov x8, #0` (`GIRA_SYS_EXIT`), `mov x0, #0`, `svc #0`, `brk #0`.
  - `.rodata` em `0x401000` (`PF_R`, offset `0x2000`, 14 bytes): `"GiraOS EL0 OK\n"`.

## 3. Ciclo de Vida do Processo (`kernel/process.hpp`)

O módulo `kernel/process.hpp` implementa `proc::Process` e `proc::ProcessTable` (freestanding C++20, sem alocação dinâmica de heap — memória física obtida exclusivamente do `pmm::PhysicalMemoryManager`).

### 3.1. `ProcessTable`, Estados e Concorrência (`linhas 22–100`, `424–539`)

- Capacidade fixa de `MAX_PROCS = 16` slots em tabela estática; toda operação mutável ou de leitura consistente adquire `gira::IrqSpinGuard(lock_)`.
- Alocação de `PID` (`next_pid_` iniciando em `1`, pulando `0` e verificando ausência de colisão em `alloc_pid_locked()`) e `ASID` de 16 bits (`next_asid_` iniciando em `1`, pulando `0`).
- **Máquina de estados (`proc::State`):** `UNUSED` → `READY` (após commit bem-sucedido em `create_from_elf64`) → `RUNNING` → `EXITED` (via `GIRA_SYS_EXIT`) ou `KILLED` (via `handle_user_fault` com `KILL_USER_PROCESS`).
- **Destruição (`destroy_process`, `linhas 424–437`):** libera todo o `VmmSpace` (`vmm.destroy(true)` devolvendo frames mapeados e tabelas ao PMM), devolve `kernel_stack_phys` ao PMM e zera o slot (`reset_slot_locked`).

### 3.2. Carregamento ELF64 W^X com Rollback Integral (`create_from_elf64`, `linhas 102–276`)

1. **Validação estática:** chama `elf_val::validate_elf64(elf_img, elf_len, summary)`. Violações `W+X` retornam `ProcErr::ERR_WX`; outros erros retornam `ProcErr::ERR_INVALID_ELF`. Confirma correspondência de arquitetura (`EM_X86_64` para `vmm::Arch::X86_64`, `EM_AARCH64` para `vmm::Arch::ARM64`).
2. **Inicialização de `VmmSpace`:** cria espaço de endereçamento isolado por processo usando `vmm::make_allocator(*pmm_)`.
3. **Mapeamento `PT_LOAD` página a página (`linhas 155–212`):** rejeita explicitamente qualquer segmento com `PF_W && PF_X` (`ERR_WX`); aloca frame zerado no PMM (`alloc_frame(true)`), copia apenas a interseção `[copy_lo, copy_hi)` do arquivo (mantendo `.bss` zerado automaticamente) e mapeia com `PERM_USER` + permissão exclusiva (`R|X`, `R|W` ou `R`).
4. **Pilha de usuário, página de guarda e pilha de kernel (`linhas 214–249`):**
   - Pilha de usuário: `USER_STACK_PAGES = 4` páginas (`16 KiB`, `PERM_READ | PERM_WRITE | PERM_USER`) imediatamente abaixo de `DEFAULT_USER_STACK_TOP = 0x000000007FFF0000ULL` (`[0x7FFEC000, 0x7FFF0000)`).
   - Página de guarda: 1 página em `guard_va = stack_base - 4096` (`0x7FFEB000`), mapeada com `PERM_GUARD | PERM_USER` (sem frame físico).
   - Pilha de kernel: 1 frame físico zerado armazenado em `kernel_stack_phys` (destinado a `TSS.RSP0` em x86_64 / `SP_EL1` em ARM64).
5. **Auditoria final W^X (`linhas 251–257`):** invoca `slot->vmm.verify_wx_invariant(&checked, &violations)`; qualquer falha ou violação aciona `rollback()`, destruindo o `VmmSpace`, liberando `kernel_stack_phys` e resetando o slot sem vazamento de frames.

### 3.3. `copy_from_user` em Duas Fases (`linhas 278–288`, `541–603`)

`copy_from_user_locked()` evita cópias parciais e acessos indevidos em duas etapas:
1. **Fase 1 (validação total):** valida o intervalo via `user_access::validate_user_range(user_va, len)` e percorre todas as páginas `[first_page .. last_page]` exigindo tradução válida em `p.vmm.translate()`, ausência de `PERM_GUARD`, presença de `PERM_READ | PERM_USER` e `pmm_->phys_to_virt(paddr) != nullptr`.
2. **Fase 2 (cópia segura):** copia os bytes página a página usando o endereço virtual de kernel obtido de `pmm_->phys_to_virt(paddr)`.

### 3.4. Despacho de Syscalls (`handle_syscall`, `linhas 290–372`)

Aceita chamadas apenas de processos em `READY` ou `RUNNING` (outros estados retornam `GIRA_EPERM`) e contabiliza `syscalls_handled`:
- **`GIRA_SYS_WRITE` (`nr = 1`):** aceita somente `fd` 1 (stdout) ou 2 (stderr) (`GIRA_EINVAL` caso contrário). Para `len == 0`, valida o ponteiro com `user_access::validate_user_range(a1, 0)` e retorna `0`. Para `len > 0`, limita o lote a `STDOUT_BUF_CAP` (256 bytes), copia via `copy_from_user_locked()` (`GIRA_EFAULT` se inválido), registra em `p->stdout_buf` e executa `write_cb_` **após soltar o spinlock** (prevenindo deadlock em callbacks de console).
- **`GIRA_SYS_EXIT` (`nr = 0`):** muda `state = State::EXITED`, grava `exit_code = static_cast<int64_t>(a0)` e retorna `GIRA_OK`.
- **`GIRA_SYS_YIELD` (`nr = 2`):** retorna `GIRA_OK`.
- **`GIRA_SYS_CLOCK_MS` (`nr = 3`):** invoca `clock_ms_` fora do lock (ou retorna `GIRA_EPERM` se relógio não injetado).
- Qualquer outro número retorna `GIRA_EINVAL`.

### 3.5. Isolamento de Falhas de Usuário (`handle_user_fault`, `linhas 374–422`)

Ao receber um `pf::FaultContext` para `pid`:
- Verifica se `fault_addr` cai em `[user_stack_guard, user_stack_guard + 4096)` ou em PTE marcada com `PERM_GUARD`.
- Verifica tentativa de execução em página não-executável (`ctx.access == EXEC && mapped && !(pte_perms & PERM_EXEC)`).
- Encaminha para `pf::handle_fault()`; quando a política determina `pf::Action::KILL_USER_PROCESS`, transita o processo para `State::KILLED` e registra `kill_reason = res.reason`, mantendo o kernel e demais processos íntegros.

## 4. Risco Técnico Rastreado para a Fase 2 — Divergência de Headers da ABI v1

Há uma **divergência ativa de ABI e colisão de include-guard** entre dois arquivos homônimos no repositório:

| Aspecto | `include/giraos_abi_v1.h` (público / legado T-23) | `kernel/abi/giraos_abi_v1.h` (kernel / Fase 1) |
|---|---|---|
| Include-guard (`linha 1`) | `#ifndef GIRAOS_ABI_V1_H` | `#ifndef GIRAOS_ABI_V1_H` (**COLISÃO**) |
| `GIRA_SYS_EXIT` | `1u` (`linha 16`) | `0` (`linha 16`) |
| `GIRA_SYS_WRITE` | `2u` (`linha 17`) | `1` (`linha 17`) |
| Demais syscalls | `READ=3`, `OPEN=4`, `CLOSE=5`, `TIME_MS=6`, `MAP=7`, `IPC_SEND=8`, `IPC_RECV=9` | `YIELD=2`, `CLOCK_MS=3`, `PLEDGE=4`, `MAX=5` |
| Códigos de erro | `GiraStatus`: `GIRA_ERR_PERM=-1`, `GIRA_ERR_INVAL=-2`, `GIRA_ERR_FAULT=-3`, `GIRA_ERR_NOSYS=-4`, `GIRA_ERR_NOMEM=-5` | `enum gira_errno`: `GIRA_EPERM=-1`, `GIRA_ENOEXEC=-8`, `GIRA_ENOMEM=-12`, `GIRA_EFAULT=-14`, `GIRA_EINVAL=-22` |
| Constantes auxiliares | `GIRAOS_USER_VA_MAX` apenas | `GIRAOS_USER_VA_MIN`, `GIRAOS_USER_VA_MAX`, `GIRAOS_PAGE_SIZE` |
| Consumidores atuais | `Makefile:74-75`, `.github/workflows/giraos.yml:378-380`, `experimental/ring3_el0.hpp:11` | `kernel/{user_access,elf_validate,page_fault,vmm,process}.hpp`, `arch/x86_64/ring3_x86.hpp`, `arch/arm64/el0_arm64.hpp`, `tests/ring3_guests/*.c`, `tests/r3_ring3_prep_test.cpp` |

### Impacto e Mitigação Planejada (Fase 2)

1. **Quebra de compilação por colisão de guard (`PF-09` em `.fase1/r1_adv_pf.md`):** incluir `include/giraos_abi_v1.h` antes de qualquer header do kernel silencia `kernel/abi/giraos_abi_v1.h`, deixando `GIRAOS_USER_VA_MIN`, `GIRAOS_PAGE_SIZE`, `GIRA_EFAULT` e `GIRA_EINVAL` indefinidos e falhando os `static_assert(GIRA_SYS_EXIT == 0 && GIRA_SYS_WRITE == 1)` em `ring3_x86.hpp:299` e `el0_arm64.hpp:245-246`.
2. **Incompatibilidade silenciosa em runtime:** um programa user-space compilado contra `include/giraos_abi_v1.h` emitiria `GIRA_SYS_EXIT (1)`, que `kernel/process.hpp` despacharia como `GIRA_SYS_WRITE (1)`.
3. **Ação obrigatória na Fase 2:** eleger uma única fonte canônica de verdade para a ABI v1 (unificando numeração de syscalls, errnos e constantes em um único header público/kernel ou separando explicitamente o legado experimental com guard e namespace distintos), atualizar `Makefile` e `.github/workflows/giraos.yml`, e cobrir o header unificado nos testes C99 e C++20.

## 5. Matriz de Validação: Host vs. `PENDENTE HARDWARE/QEMU`

### 5.1. Validado / Implementado em Host

| Item | Escopo e Evidência | Status |
|---|---|---|
| PR-1 (`docs/PLANO-RING3-EL0-PRS.md:9`) | `kernel/abi/giraos_abi_v1.h`, `kernel/user_access.hpp`, `kernel/elf_validate.hpp`, `tests/r3_ring3_prep_test.cpp` | Pronto em host (registrado em R3-C2 / `CHANGELOG.md:13`) |
| Fase 1 — Rodada 1 (PMM, VMM, `#PF`) | `kernel/pmm.hpp`, `kernel/vmm.hpp`, `kernel/page_fault.hpp`, auditorias `.fase1/r1_adv_{pmm,vmm,pf}.md`, suítes `tests/fase1_pmm_pf_test.cpp` e `tests/fase1_vmm_test.cpp` | Implementado em host (ver logs de integração da Rodada 1) |
| Fase 1 — Rodada 2 (Ring 3 / EL0 / Processos) | `arch/x86_64/ring3_x86.hpp`, `arch/arm64/el0_arm64.hpp`, `kernel/process.hpp` (incluindo `static_assert` de GDT, `STAR`, `SFMASK`, `IretFrame`, `sanitize_user_rflags`, ELF64 mínimo x86_64 e ARM64) | Código criado; execução das suítes de teste da Rodada 2 (`Test-1`/`Test-2`) **PENDENTE INTEGRAÇÃO** |

### 5.2. Permanece `PENDENTE HARDWARE/QEMU` (`NÃO EXECUTADO`)

- **Compilação bare-metal UEFI (`GIRAOS_BARE_METAL`):** `clang++` e `ld.lld` ausentes; `setup_syscall_msrs()`, `enter_ring3_iretq()` (`arch/x86_64/ring3_x86.hpp:161–239`) e `enter_el0_eret()` (`arch/arm64/el0_arm64.hpp:124–177`) não foram compilados para alvo UEFI nem executados.
- **Integração nos kernels de arquitetura (PR-2 a PR-4 em `docs/PLANO-RING3-EL0-PRS.md`):**
  - `arch/x86_64/kernel_x86.cpp`: expansão da GDT para incluir `SEL_USER_DS`/`SEL_USER_CS`, programação de `TSS.RSP0` por processo, handler assembly de `LSTAR` com `swapgs` + verificação `is_safe_sysret_rip()` (CVE-2012-0217), ativação de `CR4.SMEP`/`CR4.SMAP` e tabela de fixup de `#PF` (`STAC`/`CLAC`).
  - `arch/arm64/kernel_arm64.cpp`: separação `TTBR0_EL1` (usuário) vs. `TTBR1_EL1` (kernel) ou troca de `TTBR0_EL1` com ASID, e despacho em `on_sync()` de `SVC #0` originado em EL0 (hoje apenas `svc #0x22` de `arch_yield` em EL1).
- **Validação em emulador e silício (PR-5):** execução real em `qemu-system-x86_64` (OVMF), `qemu-system-aarch64` (AAVMF) e hardware físico dos ELF64 mínimos (`"GiraOS Ring3 OK\n"` / `"GiraOS EL0 OK\n"`) e dos 3 guests destrutivos em `tests/ring3_guests/` (`guest_kernel_read.c`, `guest_priv_insn.c`, `guest_wx_elf.c`, marcadores `[RING3-TEST-1..3] PASS`).
