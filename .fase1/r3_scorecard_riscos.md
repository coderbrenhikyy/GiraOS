# Scorecard e Matriz de Riscos — Fase 1, Rodada 3 (GiraOS)

- **Responsável:** Subagente `Doc-2` (Scorecard e Riscos — Fase 1, Rodada 3)
- **Data:** 2026-12-08
- **Fontes primárias auditadas:** `docs/RUBRICA-SCORECARD.md`, `RODADA-3-RELATORIO.md`, `docs/FASE1-REGISTRO.md`, `.fase1/r1_matriz_evidencias.md`, `.fase1/r1_adv_{pmm,vmm,pf}.md`, `.fase1/r2_adv_{process,ring3_x86,el0_arm64}.md`, `.fase1/r2_doc_ring3_el0.md`, `include/giraos_abi_v1.h`, `kernel/abi/giraos_abi_v1.h` e inspeção direta do repositório.
- **Regra de integridade:** Nenhuma nota pode violar os tetos da `docs/RUBRICA-SCORECARD.md` nem atingir Gate N2 (`7,0`) sem log real de QEMU/OVMF/AAVMF. Nenhum item é marcado como `CONCLUÍDO` sem respaldo factual correspondente.

---

## 1. Tabela de Status por Item da Fase 1

> **Estados permitidos (exclusivos):** `CONCLUÍDO`, `PARCIAL`, `PENDENTE HARDWARE/QEMU`, `NÃO EXECUTADO`.

| Item da Fase 1 | Artefatos Principais | Estado | Evidência Factual e Ressalvas |
|---|---|---|---|
| **1. Alocador de páginas físicas com liberação** | `kernel/pmm.hpp`, `tests/fase1_pmm_pf_test.cpp`, `.fase1/r1_adv_pmm.md` | `CONCLUÍDO` | Implementado em freestanding C++20 (`-Wall -Wextra -Werror` limpo, 0 `__cxa_guard`), P0 de overflow no alinhamento de `pieces[p].start` corrigido e suíte de host criada. *Ressalva:* `rebase_virt()` (P1) e coexistência de arena com `kernel/mm.hpp` em boot UEFI real permanecem sob monitoramento até validação em QEMU. |
| **2. VMM por processo com tabelas de página reais x86_64 e ARM64** | `kernel/vmm.hpp`, `tests/fase1_vmm_test.cpp`, `.fase1/r1_adv_vmm.md` | `CONCLUÍDO` | Tabelas de 4 níveis x86_64 (PML4–PT) e ARM64 (L0–L3) implementadas com rollback de OOM, hook `invalidate_tlb` e correção de vazamento de frame em `PERM_GUARD` (`is_leaf_occupied`). *Ressalva:* troca real de `CR3`/`TTBR0_EL1` em hardware/emulador segue pendente de QEMU. |
| **3. Tratador de page fault** | `kernel/page_fault.hpp`, `tests/fase1_pmm_pf_test.cpp`, `.fase1/r1_adv_pf.md` | `CONCLUÍDO` | Decodificação `#PF` x86_64 e `ESR_EL1`/`FAR_EL1` ARM64, isolamento de null-guard/kernel/guard-page/W^X e `FixupTable::seal()` (correção do P0 `PF-01` de auto-deadlock) implementados em host. *Ressalva:* captura de exceção `#PF`/Data Abort real em QEMU segue pendente. |
| **4. W^X nas tabelas de página** | `kernel/vmm.hpp` (`map_page`, `protect_page`, `verify_wx_invariant`) + auditoria | `PARCIAL` | Enforcement W^X em `map_page`/`protect_page` e auditoria `verify_wx_invariant()` implementados e revisados em host (`r1_adv_vmm.md`), porém o critério de Gate N2 da rubrica (**0 RWX verificado em PML4 real no QEMU**) não foi executado e `VMM-04` (P2: `audit_level` fail-open / `PS` / block descriptors) permanece listado. |
| **5a. Processo de usuário em Ring 3 (x86_64) e EL0 (ARM64) — código, loader e syscalls em host** | `kernel/process.hpp`, `arch/x86_64/ring3_x86.hpp`, `arch/arm64/el0_arm64.hpp`, `tests/fase1_process_elf_test.cpp`, `tests/fase1_ring3_el0_test.cpp` | `PARCIAL` | Loader ELF64 W^X, `copy_from_user` em 2 fases, `GIRA_SYS_WRITE`/`GIRA_SYS_EXIT`, `get_snapshot` (P0 corrigido), checagem `PF_X` de `e_entry` (P0 corrigido), `RFLAGS_NT`/`RFLAGS_AC` em `ring3_x86.hpp` e geradores ELF64 mínimos x86_64/ARM64 implementados. Porém permanecem abertos em `arch/arm64/el0_arm64.hpp` os P0 `EL0-01` (`msr daifset, #0xf` ausente em `enter_el0_eret`) e `EL0-02` (validação defensiva antes de `eret`), além da divergência de ABI v1. |
| **5b. Processo de usuário em Ring 3 (x86_64) e EL0 (ARM64) — execução real em QEMU/OVMF e QEMU/AAVMF** | `tools/runbook/70_qemu_ring3_smoke.sh`, `tests/ring3_guests/*.c` | `PENDENTE HARDWARE/QEMU` | Script `70_qemu_ring3_smoke.sh` validado apenas em `bash -n` (`exit 0`) e `--dry-run` (`exit 0`); sem `--dry-run`, retornou honestamente `PENDENTE HARDWARE/QEMU` (`exit 2`) por ausência de `qemu-system-x86_64`, `OVMF_CODE.fd`, `qemu-system-aarch64` e `QEMU_EFI.fd`. |
| **6. Integração no kernel e suíte de regressão** | `kernel/main.cpp`, `arch/x86_64/kernel_x86.cpp`, `arch/arm64/kernel_arm64.cpp`, `Makefile` (`verify-fase1`) | `PARCIAL` | `kernel/main.cpp` já inclui `pmm.hpp`, `vmm.hpp`, `page_fault.hpp` e `process.hpp`, e o alvo `verify-fase1` consta no `Makefile`. Contudo, `arch/x86_64/kernel_x86.cpp` ainda usa `gdt[5]` com `SEL_TSS = 0x18` (conflito `R3X-01`), `TSS.rsp[0] == 0` e ISR sem `SWAPGS` (`R3X-05`), `arch/arm64/kernel_arm64.cpp` ainda não despacha EL0/TTBR0 com ASID, e a execução completa consolidada de `make verify-fase1` (incluindo `fase1_e2e_integration_test`) está pendente de fechamento da Rodada 3. |
| **7. Cross-compile UEFI (`BOOTX64.EFI` / `BOOTAA64.EFI`) e smoke test QEMU real** | `tools/runbook/10-build.sh`, `20-qemu-x86.sh`, `21-qemu-arm64.sh`, `70_qemu_ring3_smoke.sh` | `NÃO EXECUTADO` | Bloqueado no sandbox por ausência de `clang++`, `ld.lld`, `qemu-system-x86_64`, `qemu-system-aarch64`, `OVMF_CODE.fd` e `QEMU_EFI.fd`. |

---

## 2. Scorecard Atualizado Rigorosamente pela `docs/RUBRICA-SCORECARD.md`

> **Regra de teto aplicada literalmente:**
> - **Nenhuma nota ultrapassa `6,0`** (Gate N2 = `7,0` exige log real em QEMU/OVMF/AAVMF ou silício).
> - **`Hardware Real (Dell 5558)` = `2,0`** (teto absoluto sem log de silício).
> - **`Prontidão Usuário Final` = `2,0`** (teto absoluto sem boot real).
> - **`Acessibilidade` = `3,5`** (teto atual com apenas contraste WCAG AA).

| Eixo | Baseline R3 (`v4.4.0-round3`) | Nota Fase 1 (R3) | Delta | Nível | Justificativa Literal pela `docs/RUBRICA-SCORECARD.md` | Gate Bloqueante para Nota 7 (N2) |
|---|---:|---:|---:|---|---|---|
| **1. Segurança** | 5,5 | **5,8** | +0,3 | **N1** | Cumpre integralmente Nota 5 + pipeline GDL1 em host (Nota 6 parcial) e adiciona W^X em tabelas de página 4 níveis (`vmm.hpp`), `copy_from_user` em 2 fases, `FixupTable::seal()`, sanitização `RFLAGS`/`SFMASK`/`SPSR_EL1` e proteção CVE-2012-0217. **Não atinge `6,0` pleno** enquanto persistirem P0 em `el0_arm64.hpp` (`EL0-01`/`EL0-02`), incompatibilidade GDT/`SWAPGS` em `kernel_x86.cpp` (`R3X-01`/`R3X-05`) e divergência da ABI v1; **não pode atingir `7,0`** sem QEMU. | Log real em QEMU confirmando **0 RWX em PML4 real** + `denylist.gdl1` carregada no boot *(Nota 8 exige Ring 3/EL0 real em QEMU)*. |
| **2. Robustez / Estabilidade** | 5,8 | **5,8** | 0,0 | **N1** | PMM com liberação, rollback de OOM no VMM e `FixupTable::seal()` fortalecem a base em host, mas a coluna de Nota 6 exige **testes de estresse SMP/TSan sem deadlock**, não executados nesta fase. Mantido em `5,8` (teto sem QEMU = `6,0`). | Boot e estresse estáveis em **QEMU x86_64 e ARM64** (log real). |
| **3. Armazenamento** | 6,0 | **6,0** | 0,0 | **N1+** | Sem alterações de armazenamento na Fase 1; já cumpre integralmente a Nota 6 em host e encontra-se no teto sem QEMU. | `fsck.fat -n` real + instalador >6 GB em QEMU NVMe + corte abrupto sem perda. |
| **4. Hardware Real (Dell 5558)** | 2,0 | **2,0** | 0,0 | **N0** | **Teto absoluto da rubrica sem log de silício = `2,0`.** Nenhuma validação em hardware físico foi executada. | Passo `60-hardware-3A-somente-leitura.md` + Ethernet/framebuffer em Dell 5558 físico. |
| **5. Rede** | 5,8 | **5,8** | 0,0 | **N1** | Sem alterações na pilha de rede ou cobertura `gcov` de `net/wpa2` e `net/x509` na Fase 1. | `50-fuzz.sh` com `clang++` + DHCP/DNS/HTTPS reais em QEMU virtio-net. |
| **6. Desempenho / Fluidez** | 5,5 | **5,5** | 0,0 | **N1** | Sem novos microbenchmarks de latência em host nem medição de boot-to-desktop em QEMU. | Boot-to-desktop medido em QEMU (log real). |
| **7. UI / UX** | 5,0 | **5,0** | 0,0 | **N1** | Escopo da Fase 1 é exclusivamente núcleo/memória/isolamento; UI/UX inalterado. | Transparência de estado real em host + OOBE e desktop navegáveis em QEMU. |
| **8. Acessibilidade** | 3,5 | **3,5** | 0,0 | **N0** | **Teto atual da rubrica = `3,5`** (apenas contraste WCAG AA verificado; sem navegação 100% teclado nem HiDPI). | Navegação 100% teclado (5) + HiDPI (6) + leitor de tela/árvore a11y (7). |
| **9. Qualidade de Testes** | 6,0 | **6,0** | 0,0 | **N1+** | Novas suítes da Fase 1 (`fase1_*_test.cpp`) e alvo `verify-fase1` mantêm o padrão de Nota 6 em host, mas o **teto sem jobs CI cross/QEMU/fsck verdes é `6,0`**. | Jobs CI cross-compile / QEMU / `fsck.fat` executados com log verde real. |
| **10. Manutenibilidade** | 6,0 | **6,0** | 0,0 | **N1+** | Novos headers da Fase 1 são freestanding limpos sob `-Werror`, mantendo Nota 6; dívida de Nota 7 (duplicatas CRC32/SHA256 e `ui/desktop.hpp` `< 600` LOC) e unificação da ABI v1 seguem abertas. | Consolidar CRC32/SHA256 duplicados e refatorar `ui/desktop.hpp` para `< 600` LOC. |
| **11. Governança / Supply Chain** | 6,0 | **6,0** | 0,0 | **N1+** | Sem alterações de supply chain; já no teto de Nota 6 até prova de build reprodutível bit-a-bit. | Build reprodutível (`SOURCE_DATE_EPOCH`) provado em 2 execuções com SHA-256 idênticos. |
| **12. Prontidão Usuário Final** | 2,0 | **2,0** | 0,0 | **N0** | **Teto absoluto da rubrica sem boot real = `2,0`.** Script `70_qemu_ring3_smoke.sh` adicionado ao runbook, sem execução real. | Logs verdes das etapas `10..40` + `70_qemu_ring3_smoke.sh` (QEMU) e `60` (Dell físico). |

---

## 3. Riscos Abertos e Bloqueadores para a Fase 2

### 3.1 Bloqueadores Críticos de Infraestrutura e Gate N2 (Impedem Encerramento Real da Fase 1)

1. **Ausência de toolchain cruzada e emuladores no sandbox (`NÃO EXECUTADO` / `PENDENTE HARDWARE/QEMU`):** faltam `clang++`, `ld.lld`, `qemu-system-x86_64`, `qemu-system-aarch64`, `OVMF_CODE.fd` e `QEMU_EFI.fd` (`AAVMF`). Sem esses binários, `BOOTX64.EFI`, `BOOTAA64.EFI` e o smoke test `tools/runbook/70_qemu_ring3_smoke.sh` não podem ser executados.
2. **Entrega mínima da Fase 1 ainda pendente de comprovação em QEMU:** a execução real do primeiro processo de usuário em Ring 3 (x86_64) e EL0 (ARM64) imprimindo `"GiraOS Ring3 OK\n"` / `"GiraOS EL0 OK\n"` via `GIRA_SYS_WRITE`, encerrando com código `0` via `GIRA_SYS_EXIT` e passando os 3 guests destrutivos (`tests/ring3_guests/*.c`) permanece `PENDENTE HARDWARE/QEMU`. Sem esse log serial real, a Fase 2 não pode assumir isolamento Ring 3/EL0 validado em runtime.

### 3.2 Bloqueadores Técnicos de Código (P0/P1 Abertos Antes da Fase 2)

1. **Divergência crítica entre `include/giraos_abi_v1.h` e `kernel/abi/giraos_abi_v1.h` (`PF-09` / `EL0-09` / `r2_doc_ring3_el0.md` §4):**
   - Ambos declaram o mesmo include-guard `#ifndef GIRAOS_ABI_V1_H`, quebrando a compilação se `include/giraos_abi_v1.h` preceder headers do kernel.
   - Os números de syscall e errnos são **incompatíveis**: `include/giraos_abi_v1.h` define `GIRA_SYS_EXIT = 1`, `GIRA_SYS_WRITE = 2` e `GiraStatus` (`-1..-5`), enquanto `kernel/abi/giraos_abi_v1.h` define `GIRA_SYS_EXIT = 0`, `GIRA_SYS_WRITE = 1` e `enum gira_errno` (`-1, -8, -12, -14, -22`).
   - **Bloqueio para Fase 2:** impossível compilar uma libc/SDK user-space ou novos serviços da Fase 2 sem unificar a fonte única de verdade da ABI v1.
2. **Integração bare-metal x86_64 incompleta (`R3X-01` e `R3X-05` — `P0-CRITICO`):** `arch/x86_64/kernel_x86.cpp` ainda usa `gdt[5]` com `SEL_TSS = 0x18` (colidindo com `SEL_USER_DS = 0x1B` e `SEL_USER_CS = 0x23`), mantém `TSS.rsp[0] == 0` e não executa `SWAPGS` condicional na entrada/saída do stub de ISR. Entrar em Ring 3 com esse layout causa `#GP`/`#DF`/Triple Fault imediato no QEMU.
3. **Falhas P0 abertas em `arch/arm64/el0_arm64.hpp` (`EL0-01` e `EL0-02`) e integração em `arch/arm64/kernel_arm64.cpp`:** `enter_el0_eret()` ainda não mascara interrupções (`msr daifset, #0xf`) antes de programar `SP_EL0`/`ELR_EL1`/`SPSR_EL1` (risco de sobrescrita por IRQ e retorno indevido em EL1h) nem valida defensivamente `ttbr0_val`/`elr_el1`/`sp_el0` antes do `eret`; `kernel_arm64.cpp` ainda não despacha `SVC #0` originado em EL0 nem gerencia `TTBR0_EL1` por processo.
4. **Coexistência de arena PMM vs. `MemoryManager` e transição higher-half (`r1_adv_pmm.md`):** falta `rebase_virt()` em `kernel/pmm.hpp` para quando o identity-map for removido e contrato definitivo de posse de RAM entre `pmm::init_from_boot_info()` e `MemoryManager::init()` (`kernel/mm.hpp`) no boot bare-metal.
5. **Pendências P1 residuais em `kernel/process.hpp` e `arch/arm64/el0_arm64.hpp`:** verificar fechamento de unicidade de ASID após wraparound (`alloc_asid_locked()`), redução do tempo sob `IrqSpinGuard` em `create_from_elf64()`, substituição de `<stdint.h>`/`<stddef.h>` por `../include/types.hpp` (risco `-nostdinc`/LLP64), `is_valid_el0_spsr()` aceitando `IL`/`SS`/`RES0` (`EL0-03`) e truncamento `x8` 64→32 bits em `extract_svc_args()` (`EL0-04`).

### 3.3 Achados `P2-MEDIO` Abertos Consolidados (Dívida Técnica Rastreada)

| Módulo | Fonte | Achados `P2-MEDIO` Abertos |
|---|---|---|
| **PMM (`kernel/pmm.hpp`)** | `.fase1/r1_adv_pmm.md` | (1) `reserve_frames_locked` confisca silenciosamente frames já alocados; (2) janela de corrida em `zero_bytes` fora do lock se `init_raw`/`reserve_range` concorrerem; (3) truncamento `uint64_t -> uintptr_t` em 32 bits (`ARM32`); (4) `init_raw` retorna `true` com 0 frames livres quando `meta_frames == frames`; (5) pegada de ~36 KiB por instância na stack/BSS. |
| **VMM (`kernel/vmm.hpp`)** | `.fase1/r1_adv_vmm.md` | `VMM-04` (`audit_level` fail-open em `table_ptr == nullptr` e sem detecção de `PS`/block descriptors/`X86_US` na faixa kernel); `VMM-07` (`unmap_page` não poda tabelas intermediárias vazias + ausência de destrutor RAII); `VMM-08` (`destroy_level` silencia vazamento se `table_ptr == nullptr`); `VMM-09` (`init()` não valida `root` contra `addr_mask()`). |
| **Page Fault (`kernel/page_fault.hpp`)** | `.fase1/r1_adv_pf.md` | `PF-06` (fallback silencioso para `EC` inválido em `decode_arm64_abort`); `PF-07` (`is_guard_page` e W^X ignorados na classificação em modo kernel); `PF-08` (`GIRAOS_USER_VA_MAX` fixo em 47 bits vs. ARM64 `T0SZ=16`); `PF-09` (colisão de guard `GIRAOS_ABI_V1_H`). |
| **Processos (`kernel/process.hpp`)** | `.fase1/r2_adv_process.md` | (1) `GIRA_SYS_WRITE` trunca `a2` para `STDOUT_BUF_CAP` antes de `validate_user_range`; (2) `copy_from_user` não rejeita processos `EXITED`/`KILLED` e `len == 0` não checa mapeamento; (3) segmento `PT_LOAD` com `seg.flags == 0` promovido para `PERM_READ`; (4) ausência de destrutor em `ProcessTable`; (5) fallback de `alloc_pid_locked()` e possível retorno negativo em `GIRA_SYS_CLOCK_MS`. |
| **Ring 3 x86_64 (`arch/x86_64/ring3_x86.hpp`)** | `.fase1/r2_adv_ring3_x86.md` | `R3X-06` (vazamento de `FS`/`GS` e FPU/XMM do kernel em `enter_ring3_iretq`); `R3X-07` (`setup_syscall_msrs` não valida `lstar_handler` canônico de kernel); `R3X-08` (`build_iret_frame` aceita `user_rsp == GIRAOS_USER_VA_MIN`, invadindo null-guard no 1º `push`). |
| **EL0 ARM64 (`arch/arm64/el0_arm64.hpp`)** | `.fase1/r2_adv_el0_arm64.md` | `EL0-05` (dependência implícita de `TCR_EL1.AS == 1` e `PARange >= 48` em `encode_ttbr0`); `EL0-06` (vazamento potencial de NEON/FP `v0..v31` e `TPIDR_EL0`); `EL0-07` (`is_svc0_from_el0` não verifica origem EL0 via `SPSR_EL1`); `EL0-08` (`build_el0_frame` sem `[[nodiscard]]` e aceita `sp_el0 == GIRAOS_USER_VA_MIN`); `EL0-09` (colisão `GIRAOS_ABI_V1_H`). |
