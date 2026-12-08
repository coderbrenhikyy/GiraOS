# GiraOS Elite — Fase 1, Rodada 1: Registro Factual e Plano de Execução

- **Fase / Rodada:** Fase 1 — Rodada 1
- **Responsável por este documento:** Subagente `Doc-1` (Documentação e Registro da Fase 1)
- **Commit base inspecionado:** `1ce9817` (`fix(bare-metal,tools): corrige compilacao audio_x86/kernel_x86/kernel_arm64/virtio_input, flush_all ARM64, summary GiraDev e master_md .bin`)
- **Data da verificação:** 2026-12-08
- **Regra de integridade:** Nenhuma saída de teste ou status `PASS` é registrado sem execução literal verificável. Itens dependentes de toolchain cruzada ou emulador/hardware constam explicitamente como `NÃO EXECUTADO` / `PENDENTE HARDWARE/QEMU`.

## 1. Verificação Factual da Base de Partida

Todos os pontos abaixo foram confirmados por inspeção direta do código-fonte no repositório (`/working_dir/c_92f5e2410b3b2de0/giraos_repo`) e do ambiente local de execução.

| # | Item da Auditoria | Evidência (Arquivo e Linhas) | Confirmação Factual |
|---|---|---|---|
| 1a | Threads de kernel preemptivas sem processos / Ring 3 ativo | `kernel/kthread.hpp:5-10`, `kernel/kthread.hpp:31-68`, `kernel/kthread.hpp:94-106` | **CONFIRMADO.** `kt::Thread` e `kt::System` implementam apenas threads de kernel preemptivas (`MAX_THREADS = 48`, `MAX_CPUS = 16`, prioridades `P_IDLE`/`P_NORMAL`/`P_HIGH`). Não há estrutura de processo, `PID` isolado, tabela de páginas (`CR3`/`TTBR0`) por tarefa ou contexto de usuário (Ring 3/EL0). |
| 1b | `experimental/ring3_el0.hpp` é modelo em RAM fora do binário bare-metal | `experimental/ring3_el0.hpp:2-9`, `experimental/ring3_el0.hpp:38-48`, `experimental/ring3_el0.hpp:101-124`; `docs/PLANO-RING3-EL0-PRS.md:3` | **CONFIRMADO.** O cabeçalho declara explicitamente *"MODELO DE REFERENCIA EM RAM (experimental/)"* e *"Este modulo NAO entra no binario bare-metal (build.sh)"* (linhas 2–3, 8). `ring3::UserProcess` simula VMAs e `dispatch_syscall` apenas em memória de host; não existe referência a `ring3_el0.hpp` em `build.sh`, `kernel/`, `arch/` ou `boot/`. `docs/PLANO-RING3-EL0-PRS.md:3` confirma que Ring 3 / EL0 não está implementado em produção. |
| 2 | Alocador físico em arena bump sem liberação individual de páginas | `kernel/mm.hpp:5-10`, `kernel/mm.hpp:94-109`, `kernel/mm.hpp:173-178` | **CONFIRMADO.** `MemoryManager` opera sobre uma única arena contígua (`heap_base_`, `heap_cap_`, `heap_offset_`, `peak_`), com alocação monotônica (`alloc()`, linhas 94–105) e devolução restrita a marcas LIFO em bloco (`mark()`/`release_to()`, linhas 108–109). Não existe alocador por frame de 4 KiB (bitmap/buddy/free-list) nem liberação individual de páginas físicas. |
| 3a | Sistema de arquivos real em produção: FAT32 R/W + GPT sobre `block::Device` | `kernel/fat32_rw.hpp:2-8`, `kernel/fat32_rw.hpp:113-124`, `kernel/fat32_rw.hpp:622`; `kernel/installer.hpp:7`; `arch/x86_64/hal_x86.cpp:21`; `arch/arm64/hal_arm64.cpp:19`; `kernel/vfs.hpp:5-25` | **CONFIRMADO.** `fat32::Volume` e as rotinas GPT (`read_partitions`, `write_gpt_layout`) são o backend persistente real sobre `block::Device` (NVMe, AHCI, USB MSC, RAM), integrado diretamente nas HALs x86_64/ARM64 e no instalador, enquanto `kernel/vfs.hpp` (OmniFS) mantém a árvore em RAM com `backed_by_disk` apontando para o volume FAT32. |
| 3b | `experimental/girafs.hpp` é protótipo em RAM fora do bare-metal | `experimental/girafs.hpp:2-7`, `experimental/girafs.hpp:35-46`; `Makefile:28` | **CONFIRMADO.** Marcado como *"MODELO DE REFERENCIA EM RAM (experimental/)"* e excluído de `build.sh` (linhas 2–3). `girafs::Volume4Kn` usa buffer estático em RAM (`blocks[32][4096]`, `MAX_FILES = 12`) sem driver de bloco real; é referenciado apenas pelo teste de host `t33_girafs_dual_sb_test` (`Makefile:28`). |
| 4a | Estado atual x86_64: GDT/TSS/IDT/PML4 apenas Ring 0 | `arch/x86_64/kernel_x86.cpp:38-47`, `arch/x86_64/kernel_x86.cpp:60-61`, `arch/x86_64/kernel_x86.cpp:305`, `arch/x86_64/kernel_x86.cpp:318`, `arch/x86_64/kernel_x86.cpp:436-483`, `arch/x86_64/kernel_x86.cpp:646-707` | **CONFIRMADO.** `PerCpu::gdt[5]` tem apenas Null (`0x00`), Código Ring 0 (`0x08`), Dados Ring 0 (`0x10`) e TSS de 16 bytes (`SEL_TSS = 0x18`, slots 3–4); não há segmentos DPL 3. `pc.tss.ist[0]` protege `#DF`/`#MC` (linha 461), mas `pc.tss.rsp[0]` (`RSP0`) permanece zerado (linha 459). A IDT (`g_idt[256]`) usa `sel = 0x08` e `attr = 0x8E` (DPL 0 em todos os 256 vetores, linhas 441–443). Não há configuração de `SYSCALL`/`SYSRET` (`STAR`/`LSTAR`/`SFMASK`), `swapgs`, `SMEP` ou `SMAP`. A paginação (`g_pml4`, linhas 664–707) é um mapa identidade único global com `PT_P`/`PT_RW`/`PT_NX`, W^X na imagem PE, página 0 ausente e guardas de pilha, sem bit `PT_US` nem PML4 por processo. |
| 4b | Estado atual ARM64: VBAR_EL1/TTBR0_EL1 apenas EL1 (sem EL0 ativo) | `arch/arm64/kernel_arm64.cpp:39-40`, `arch/arm64/kernel_arm64.cpp:85-128`, `arch/arm64/kernel_arm64.cpp:174-191`, `arch/arm64/kernel_arm64.cpp:405`, `arch/arm64/kernel_arm64.cpp:493-503`, `arch/arm64/kernel_arm64.cpp:545-575`, `arch/arm64/kernel_arm64.cpp:722-805` | **CONFIRMADO.** `gira_arm_vectors` instala 16 vetores em `VBAR_EL1` (com preservação de `TPIDR_EL0`/`TPIDRRO_EL0` no `Frame`, `[T-05]`, linhas 39–40 e 174–191, e reserva de stubs `gira_k >= 8`). Porém todas as threads partem em EL1h (`f->spsr = 0x5 \| (1u<<9) \| (1u<<8) \| (1u<<6)`, linha 405) e o único `SVC` tratado é `svc #0x22` para `arch_yield()` (linhas 495–496, 510). A MMU própria ativa `TTBR0_EL1` (`g_a64_root`, linha 724) herdando `TCR_EL1`/`MAIR_EL1` do firmware, com mapa identidade único global, W^X nas seções PE, página 0 desmapeada e guardas de pilha — sem `TTBR1_EL1`, sem permissões de página EL0 (`AP[1]` ausente; apenas `A64_AP_RO` para EL1 e `A64_UXN` ativo na imagem) e sem despacho de processos EL0. |
| 5 | Ferramentas de cross-compile e emulação ausentes no ambiente | Verificação direta de ambiente (`command -v` e `find /usr/share /usr/lib`) | **CONFIRMADO.** `clang++`, `ld.lld`, `qemu-system-x86_64`, `qemu-system-aarch64` e firmwares `OVMF`/`AAVMF` (`QEMU_EFI`) estão **ausentes** neste ambiente. Disponíveis apenas ferramentas de host (`g++`, `gcc`, `make`, `python3`). Qualquer compilação UEFI bare-metal ou boot em emulador permanece `NÃO EXECUTADO` / `PENDENTE HARDWARE/QEMU`. |

### Inventário Literal de Ferramentas no Ambiente Local

| Ferramenta / Recurso | Disponibilidade | Caminho Encontrado | Status de Validação |
|---|---|---|---|
| `clang++` | AUSENTE | — | `NÃO EXECUTADO` / `PENDENTE HARDWARE/QEMU` |
| `ld.lld` | AUSENTE | — | `NÃO EXECUTADO` / `PENDENTE HARDWARE/QEMU` |
| `qemu-system-x86_64` | AUSENTE | — | `NÃO EXECUTADO` / `PENDENTE HARDWARE/QEMU` |
| `qemu-system-aarch64` | AUSENTE | — | `NÃO EXECUTADO` / `PENDENTE HARDWARE/QEMU` |
| `OVMF` / `AAVMF` / `QEMU_EFI` | AUSENTE | — | `NÃO EXECUTADO` / `PENDENTE HARDWARE/QEMU` |
| `nasm` / `cmake` | AUSENTE | — | `NÃO EXECUTADO` |
| `g++` | PRESENTE | `/usr/bin/g++` | Disponível para suítes de host (ASan/UBSan) |
| `gcc` | PRESENTE | `/usr/bin/gcc` | Disponível para utilitários/testes de host |
| `make` | PRESENTE | `/usr/bin/make` | Disponível para alvos de host e lint |
| `python3` | PRESENTE | `/usr/bin/python3` | Disponível para scripts de verificação |

## 2. Plano e Registro da Fase 1 — Rodada 1 (10 Subagentes)

A Rodada 1 da Fase 1 está particionada em **10 subagentes com escopos de escrita estritamente disjuntos** (3 implementação, 3 revisão adversarial, 2 testes e 2 documentação), evitando conflitos de edição concorrente.

| Subagente | Categoria | Escopo Disjunto Planejado | Status na Rodada 1 |
|---|---|---|---|
| `Impl-1` | Implementação (1/3) | Gerenciamento de memória física por página de 4 KiB (alocação e liberação individual de frames, superando a arena bump de `kernel/mm.hpp`) | `EM ANDAMENTO / PENDENTE INTEGRAÇÃO` |
| `Impl-2` | Implementação (2/3) | Infraestrutura de paginação, tratamento de `#PF` / `page_fault.hpp` e primitivas de isolamento de espaço de endereço (W^X, validação de intervalos) | `EM ANDAMENTO / PENDENTE INTEGRAÇÃO` |
| `Impl-3` | Implementação (3/3) | Fundações de processos / ABI de syscalls / integração de subsistemas de base da Fase 1 em escopo disjunto | `EM ANDAMENTO / PENDENTE INTEGRAÇÃO` |
| `Adv-1` | Adversarial (1/3) | Auditoria adversarial de memória física (PMM: double-free, OOB, overflow de endereço/contagem, alinhamento, concorrência) | `EM ANDAMENTO / PENDENTE INTEGRAÇÃO` |
| `Adv-2` | Adversarial (2/3) | Auditoria adversarial de paginação, `#PF`, política W^X e isolamento Ring 3 / EL0 (endereços não-canônicos, sobreposição de VMAs, bypass de permissão) | `EM ANDAMENTO / PENDENTE INTEGRAÇÃO` |
| `Adv-3` | Adversarial (3/3) | Auditoria adversarial de processos/threads, superfície de ABI/syscalls e consistência de armazenamento | `EM ANDAMENTO / PENDENTE INTEGRAÇÃO` |
| `Test-1` | Testes (1/2) | Testes unitários e de estresse em host (`g++` + ASan/UBSan) para alocador de páginas e tratamento de falhas de página | `EM ANDAMENTO / PENDENTE INTEGRAÇÃO` |
| `Test-2` | Testes (2/2) | Testes de regressão em host (`g++` + ASan/UBSan), ABI/isolamento e verificação de conformidade freestanding | `EM ANDAMENTO / PENDENTE INTEGRAÇÃO` |
| `Doc-1` | Documentação (1/2) | Criação exclusiva de `docs/FASE1-REGISTRO.md` (verificação factual da base de partida, matriz da Rodada 1 e reservas de evidência) | `CONCLUÍDO (BASE REGISTRADA; TESTES PENDENTES)` |
| `Doc-2` | Documentação (2/2) | Documentação técnica e arquitetural complementar da Fase 1 em arquivos disjuntos de `docs/FASE1-REGISTRO.md` | `EM ANDAMENTO / PENDENTE INTEGRAÇÃO` |

## 3. Registro de Saída Literal dos Testes — Rodada 1 (Host)

> **Status atual:** `NÃO EXECUTADO` / `PENDENTE INTEGRAÇÃO`
>
> Esta seção está reservada para colar a saída literal (stdout/stderr + código de saída) dos comandos executados após a integração dos 10 subagentes da Rodada 1. Nenhum resultado deve ser resumido sem o log correspondente.

### 3.1. Compilação e Testes de Host (`g++`, ASan + UBSan)

- **Comando previsto:** *(a preencher na integração — ex.: `make verify-r3` e novos alvos da Fase 1)*
- **Status:** `NÃO EXECUTADO` / `PENDENTE INTEGRAÇÃO`

```text
[RESERVADO — aguarda execução literal após integração da Rodada 1]
```

### 3.2. Verificação Freestanding / Lint Estático

- **Comando previsto:** *(a preencher na integração — ex.: `make freestanding-lint`)*
- **Status:** `NÃO EXECUTADO` / `PENDENTE INTEGRAÇÃO`

```text
[RESERVADO — aguarda execução literal após integração da Rodada 1]
```

## 4. Validação Bare-Metal, Cross-Compile e QEMU (x86_64 e ARM64)

> **Status atual:** `NÃO EXECUTADO` / `PENDENTE HARDWARE/QEMU`
>
> Conforme verificado na Seção 1, este ambiente não possui `clang++`, `ld.lld`, `qemu-system-x86_64`, `qemu-system-aarch64` nem firmwares `OVMF`/`AAVMF`. Portanto, nenhuma validação de compilação UEFI PE/COFF, troca de privilégio Ring 3 / EL0 em silício/emulador ou boot bare-metal foi executada nesta rodada.

| Alvo de Validação | Pré-requisito Ausente | Status |
|---|---|---|
| Cross-compile UEFI x86_64 (`BOOTX64.EFI`) | `clang++`, `ld.lld` | `NÃO EXECUTADO` / `PENDENTE HARDWARE/QEMU` |
| Cross-compile UEFI ARM64 (`BOOTAA64.EFI`) | `clang++`, `ld.lld` | `NÃO EXECUTADO` / `PENDENTE HARDWARE/QEMU` |
| Boot e testes seriais QEMU x86_64 | `qemu-system-x86_64`, `OVMF` | `NÃO EXECUTADO` / `PENDENTE HARDWARE/QEMU` |
| Boot e testes seriais QEMU ARM64 | `qemu-system-aarch64`, `AAVMF` | `NÃO EXECUTADO` / `PENDENTE HARDWARE/QEMU` |
| Validação em hardware físico (Dell Inspiron 5558 / ARM64) | Hardware físico + mídia UEFI | `NÃO EXECUTADO` / `PENDENTE HARDWARE/QEMU` |

```text
[RESERVADO — aguarda logs seriais literais de QEMU/OVMF/AAVMF e hardware físico]
```
