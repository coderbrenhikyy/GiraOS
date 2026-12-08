# Plano T-30 Fatiado em PRs Pequenos — Preparação Ring 3 / EL0 (`GIRA-26`)

**Status honesto:** **PREPARAÇÃO APENAS** (Ring 3 / EL0 **NÃO** está implementado em produção; validação de troca de privilégio exige QEMU/OVMF + toolchain cruzada).

## Ordem de PRs (Incremental, Testável e Reversível)

| PR | Escopo | Critério de Aceite Mensurável | Status |
|---|---|---|---|
| **PR-1** | `kernel/abi/giraos_abi_v1.h`, `kernel/user_access.hpp` (validação de intervalo/canonicidade), `kernel/elf_validate.hpp` (rejeição W+X, alinhamento, limites, sobreposição) | `tests/r3_ring3_prep_test.cpp` 100% GREEN sob ASan+UBSan + `make freestanding-lint` PASS | **PRONTO EM HOST (R3-C2)** |
| **PR-2** | PML4 por processo (`arch/x86_64/`) com metade inferior exclusiva de usuário (`< 0x0000800000000000`) e metade superior kernel sem bit `PT_US` | Log QEMU confirmando isolamento de tabelas entre 2 espaços de endereço | `PENDENTE (QEMU)` |
| **PR-3** | Configuração de MSRs `STAR`/`LSTAR`/`SFMASK` (`SYSCALL`/`SYSRET`), `TSS.RSP0`, ativação de `SMEP`/`SMAP` (CR4 bits 20/21) | Guest Ring 3 executa `SYS_WRITE` + `SYS_EXIT` em QEMU sem falha | `PENDENTE (QEMU)` |
| **PR-4** | `copy_from_user` / `copy_to_user` com tabela de fixup em `#PF` (`STAC`/`CLAC`) | Ponteiro inválido em syscall retorna `-EFAULT` sem `panic()` | `PENDENTE (QEMU)` |
| **PR-5** | Execução dos 3 testes destrutivos (`tests/ring3_guests/`) no runbook QEMU | Todos os 3 marcadores `[RING3-TEST-1..3] PASS` presentes no log serial | `PENDENTE (QEMU)` |
