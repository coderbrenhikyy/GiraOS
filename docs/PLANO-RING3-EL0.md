# GiraOS Elite — Plano Arquitetural de Ring 3 / EL0 Real (T-30)

> **Status na v2.4:** Planejamento concluído; execução em hardware/QEMU planejada para **v3.0** após validação em silício da Fase 1 e Fase 2. O módulo atual `experimental/ring3_el0.hpp` é apenas **modelo de referência em RAM** (corrigido em T-13).

## 1. Objetivo e Divisor de Águas
Separar completamente a execução de aplicativos do kernel em privilégio reduzido (**Ring 3** em x86_64 e **EL0** em ARM64), garantindo que nenhum erro ou código malicioso em aplicativo possa ler memória do kernel, sobrescrever código executável ou derrubar o sistema via ponteiro inválido em syscall.

## 2. Arquitetura x86_64 (Ring 3)
1. **Entrada/Saída rápida de syscall (`SYSCALL`/`SYSRET`):**
   - Configurar MSRs `IA32_STAR` (seletores GDT kernel CS/SS e user CS/SS), `IA32_LSTAR` (ponto de entrada `gira_syscall_entry`) e `IA32_FMASK` (mascarar `IF`/`DF`/`TF`).
   - Usar `SWAPGS` na entrada/saída de Ring 3 para acessar `x86k::PerCpu` sem expor o `GS` do usuário.
   - Salvar `RSP` de usuário, trocar para `TSS.RSP0` (pilha de kernel dedicada por thread).
2. **Isolamento de Memória e Hardware:**
   - **PML4 por processo:** metade superior (`0xFFFF800000000000+`) mapeada somente supervisor (`U/S=0`), metade inferior (`0x0000000000001000..GIRAOS_USER_VA_MAX`) com `U/S=1` e `W^X` estrito (`NX=1` em dados/pilha, `RW=0` em código).
   - Ativar **SMEP** (`CR4.SMEP`, bit 20) e **SMAP** (`CR4.SMAP`, bit 21) no boot x86_64.
3. **Cópia segura (`copy_from_user` / `copy_to_user`):**
   - Validar intervalo `[ptr, ptr+len) <= GIRAOS_USER_VA_MAX` antes da cópia.
   - Executar cópia sob `STAC`/`CLAC` com tabela de fixup de `#PF` (`.ex_table`): se ocorrer falha de página durante cópia, o tratador `#PF` desvia `RIP` para o rótulo de erro e a syscall retorna `GIRA_ERR_FAULT` sem pânico.

## 3. Arquitetura ARM64 (EL0)
1. **Espaço de endereçamento:** `TTBR1_EL1` fixo para o kernel; `TTBR0_EL1` por processo com **ASID** único (evita flush global de TLB em troca de contexto).
2. **Permissões e Hardware:** páginas de usuário com `AP[1:0] = 01` (RW EL0/EL1) ou `11` (RO EL0/EL1) + `UXN`/`PXN` estritos (`W^X`); ativar **PAN** (`SCTLR_EL1.SPAN=0` / `PSTATE.PAN`) quando suportado.
3. **Syscalls e TLS:** entrada via `SVC #0` (vetor EL0 síncrono, `gira_k >= 8` já preparado em T-05), retorno via `ERET`. `TPIDR_EL0` e `TPIDRRO_EL0` já são salvos/restaurados por thread (T-05).

## 4. Loader ELF64, libc Mínima, Processos e IPC
- **Loader ELF64:** validar cabeçalho ELF (`e_machine`, `PT_LOAD`), alinhamento de página, `W^X` por segmento (`PF_W && PF_X` rejeitado), ASLR de base/pilha via `crypto::rng().fill_ephemeral()`.
- **ABI pública:** `include/giraos_abi_v1.h` (C99 estrito + C++20 validado em T-23).
- **Processos:** `spawn(path, argv, envp)` (preferido a `fork` em microkernel/freestanding), IPC por canais com capacidade limitada e transferência de descritores.

## 5. Ordem de Migração de Aplicativos
1. **Lote 1 (obrigatório antes de migrar o resto):** Terminal, Arquivos, Configurações, Navegador.
2. **Lote 2:** Editores (Lume, Revela, IDE) e utilitários.

## 6. Critério de Saída Obrigatório (Teste Vermelho-Primeiro)
Nenhum PR de T-30 fecha sem passar os 3 testes destrutivos abaixo em QEMU x86_64 e ARM64:
1. Processo em EL0/Ring 3 tenta ler endereço de kernel (`0xFFFF800000000000`) ⇒ **morre com `#PF` / Data Abort**, kernel permanece íntegro.
2. Processo em EL0/Ring 3 tenta escrever em sua própria página de código (`RX`) ⇒ **morre com falha de proteção**, kernel permanece íntegro.
3. Processo chama `GIRA_SYS_WRITE` com ponteiro inválido/kernel ⇒ syscall retorna **`GIRA_ERR_FAULT`** sem derrubar o kernel.
