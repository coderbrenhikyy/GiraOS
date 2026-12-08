# Revisão Adversarial — `arch/arm64/el0_arm64.hpp` (Fase 1, Rodada 2 — Adv-3)

- **Alvo auditado:** `arch/arm64/el0_arm64.hpp` (332 linhas)
- **Compilação verificada:** `g++ -std=c++20 -O2 -Wall -Wextra -Werror -fno-exceptions -fno-rtti -fno-threadsafe-statics -ffreestanding -x c++ -fsyntax-only -I. arch/arm64/el0_arm64.hpp` -> **EXIT 0 (0 avisos)** (também **EXIT 0** com `-Wconversion -Wshadow -Wsign-conversion -Wundef -Wcast-qual`)
- **Resumo de severidade:**
  - `P0-CRITICO`: 2 achados
  - `P1-ALTO`: 2 achados
  - `P2-MEDIO`: 5 achados
  - `OK`: 5 itens validados

---

## Resumo Executivo dos Achados

| ID | Severidade | Linhas | Componente | Resumo |
| :--- | :--- | :--- | :--- | :--- |
| EL0-01 | `P0-CRITICO` | 125–176 | `enter_el0_eret` | Não mascara interrupções (`msr daifset, #0xf`) antes de gravar `SP_EL0`/`ELR_EL1`/`SPSR_EL1` e zerar `x0..x30`; IRQ/FIQ nessa janela sobrescreve `ELR_EL1`/`SPSR_EL1` e corrompe o `eret` (risco de retorno em EL1h ou crash) |
| EL0-02 | `P0-CRITICO` | 125–138 | `enter_el0_eret` | Não valida `ttbr0_val` (aceita `0`/desalinhado), `frame.elr_el1` (não-canônico/kernel/desalinhado 4B) nem `frame.sp_el0` (não-canônico/kernel/desalinhado 16B) antes de `msr` + `eret` |
| EL0-03 | `P1-ALTO` | 47–49 | `is_valid_el0_spsr` | Verifica apenas `M[4:0]` e `DAIF[9:6]`; aceita `SPSR_IL_BIT` (bit 20), `SPSR_SS_BIT` (bit 21), `PAN`/`UAO`/`ALLINT` e bits `RES0` (`[63:32]`, bit 5), divergindo de `sanitize_spsr_el0` |
| EL0-04 | `P1-ALTO` | 108 | `extract_svc_args` | Truncamento silencioso de `tf.x[8]` (`uint64_t`) para `uint32_t` permite *syscall aliasing* via bits `[63:32]` não-nulos em `x8` |
| EL0-05 | `P2-MEDIO` | 53–58 | `encode_ttbr0` | Codifica ASID de 16 bits em `[63:48]` sem exigir/documentar `TCR_EL1.AS == 1` (se `AS == 0`, bits `[63:56]` são ignorados -> *ASID aliasing*) e assume 48-bit PA sem checar `ID_AA64MMFR0_EL1.PARange` |
| EL0-06 | `P2-MEDIO` | 139–170 | `enter_el0_eret` | Zera apenas `x0..x30` (descartando `frame.x[0..30]` silenciosamente) e não zera registradores NEON/FP (`v0..v31`, `FPCR`, `FPSR`) nem `TPIDR_EL0` (risco de vazamento de dados do kernel para EL0) |
| EL0-07 | `P2-MEDIO` | 61–65 | `is_svc0_from_el0` | `ESR_EL1.EC == 0x15` indica `SVC` AArch64, mas não distingue sozinho EL0 de EL1 (depende do vetor de exceção ou verificação de `SPSR_EL1`) |
| EL0-08 | `P2-MEDIO` | 89–102 | `build_el0_frame` | Falta `[[nodiscard]]` no retorno `bool` e aceita `sp_el0 == GIRAOS_USER_VA_MIN` (`0x10000`), onde o primeiro push (pilha descendente) atinge imediatamente o null-guard (`0xFFF0`) |
| EL0-09 | `P2-MEDIO` | 12 | `abi/giraos_abi_v1.h` | Colisão de include-guard `GIRAOS_ABI_V1_H` com `include/giraos_abi_v1.h` caso ambos sejam incluídos na mesma unidade de tradução |

---

## 1. Validação e Sanitização de `SPSR_EL1`

### [OK] `sanitize_spsr_el0` (`linhas 22–27, 41–44`)
- `SPSR_MODE_MASK = 0x1FULL` (M[4:0]), `SPSR_DAIF_MASK = 0xFULL << 6` (D, A, I, F em [9:6]), `SPSR_IL_BIT = 1ULL << 20`, `SPSR_SS_BIT = 1ULL << 21` e `SPSR_NZCV_MASK = 0xF0000000ULL` ([31:28]) estão corretos conforme ARMv8-A ARM.
- A expressão `(spsr & ~forbidden) & SPSR_NZCV_MASK` (linha 43) aplica **whitelist estrita de `NZCV`**, garantindo `M[4:0] = 00000` (EL0t AArch64, bloqueando EL1 e AArch32), `DAIF = 0000` (interrupções habilitadas), `IL = 0`, `SS = 0` e todos os bits privilegiados/reservados zerados.

### [P1-ALTO] EL0-03 — `is_valid_el0_spsr` aceita `IL`, `SS`, `PAN`, `UAO`, `ALLINT` e bits `RES0` (`linhas 47–49`)
- **Problema:** `return (spsr & 0x1FULL) == 0ULL && (spsr & (0xFULL << 6)) == 0ULL;` testa apenas `M[4:0]` e `DAIF[9:6]`.
- **Vetor de falha:** Valores como `SPSR_IL_BIT` (`1ULL << 20`, dispara *Illegal Execution State* imediato no `eret`), `SPSR_SS_BIT` (`1ULL << 21`, força *Software Step*), `PAN` (bit 22), `UAO` (bit 23), `ALLINT` (bit 13) ou qualquer bit `RES0` em `[63:32]` e bit 5 retornam `true`, contradizendo a política de whitelist de `sanitize_spsr_el0` (linha 43).
- **Correção recomendada:** Validar `(spsr & ~SPSR_NZCV_MASK) == 0ULL` (equivalente a `spsr == sanitize_spsr_el0(spsr)`).

---

## 2. `TTBR0_EL1`, Barreiras, TLB e Transição `ERET`

### [OK] `encode_ttbr0` e sequência de barreiras/TLBI (`linhas 36–37, 53–58, 130–135`)
- `encode_ttbr0` rejeita `root_phys == 0` (linha 54), desalinhamento de 4 KiB (`TTBR0_PAGE_MASK = 0xFFFULL`, linha 55) e bits acima de 48 bits (`~TTBR0_BADDR_MASK`, linha 56), posicionando `asid` corretamente em `[63:48]` e `BADDR` em `[47:12]` com `CnP = 0` (linha 57).
- A sequência `dsb ish` -> `msr ttbr0_el1, %0` -> `isb` -> `tlbi vmalle1is` -> `dsb ish` -> `isb` (linhas 130–135) garante visibilidade das tabelas de páginas, sincronização de contexto da troca de `TTBR0_EL1` e invalidação completa de TLB no domínio Inner Shareable antes do `eret`.

### [P0-CRITICO] EL0-01 — Janela sem máscara de DAIF em `enter_el0_eret` (`linhas 125–176`)
- **Problema:** `enter_el0_eret` grava `TTBR0_EL1` (linha 131), `SP_EL0` (linha 136), `ELR_EL1` (linha 137), `SPSR_EL1` (linha 138) e zera `x0..x30` (linhas 139–169) **sem executar `msr daifset, #0xf`** previamente.
- **Vetor de falha:** Se uma IRQ, FIQ ou SError ocorrer em EL1 entre a linha 137 (`msr elr_el1`) e a linha 170 (`eret`), a CPU sobrescreve `ELR_EL1` e `SPSR_EL1` com o endereço de retorno em EL1 e `PSTATE` de EL1h. Quando o tratador de interrupção retornar ou se o estado for restaurado de forma inconsistente após `x0..x30` já terem sido zerados, o `eret` da linha 170 pode retornar em **EL1h** ou saltar para endereço inválido com pilha/registradores corrompidos.
- **Correção recomendada:** Emitir `msr daifset, #0xf` (seguido de `isb`) no início do bloco `asm volatile`, antes de alterar `TTBR0_EL1`, `SP_EL0`, `ELR_EL1` e `SPSR_EL1` — o `eret` restaurará `PSTATE.DAIF = 0000` atomicamente a partir de `SPSR_EL1`.

### [P0-CRITICO] EL0-02 — `enter_el0_eret` não valida `ttbr0_val`, `elr_el1` nem `sp_el0` (`linhas 125–138`)
- **Problema:** Embora `frame.spsr_el1` seja sanitizado na linha 126, `enter_el0_eret` aceita `ttbr0_val`, `frame.elr_el1` e `frame.sp_el0` sem qualquer checagem defensiva.
- **Vetor de falha:** Se o chamador passar um `ttbr0_val == 0` (ex.: erro ignorado de `encode_ttbr0`), `BADDR` desalinhado, ou um `El0TrapFrame` não construído via `build_el0_frame` (com `elr_el1` em espaço de kernel ou desalinhado a 4B, ou `sp_el0` desalinhado a 16B), a rotina escreve os valores corrompidos nos registradores de sistema e executa `eret`.
- **Correção recomendada:** Validar em `enter_el0_eret` antes do `asm`: `(ttbr0_val & TTBR0_BADDR_MASK) != 0ULL && (ttbr0_val & TTBR0_PAGE_MASK) == 0ULL`, `user_access::is_canonical_user_addr(elr_val) && (elr_val & 3ULL) == 0ULL`, e `user_access::is_canonical_user_addr(sp_val) && (sp_val & 15ULL) == 0ULL`, entrando em loop de pânico/halt caso falhe.

### [P2-MEDIO] EL0-05 — Dependência implícita de `TCR_EL1.AS == 1` e `PARange >= 48` em `encode_ttbr0` (`linhas 53–58`)
- **Problema:** `encode_ttbr0` sempre grava um ASID de 16 bits em `[63:48]` e permite `BADDR` de até 48 bits. Em ARMv8-A, se `TCR_EL1.AS == 0` (padrão de reset: ASID de 8 bits), os bits `[63:56]` são ignorados pelo hardware, causando **colisão silenciosa de ASID** (ex.: ASID `0x0101` colide com `0x0001`). Da mesma forma, CPUs com `ID_AA64MMFR0_EL1.PARange < 48` (ex.: 40 ou 44 bits) geram Address Size Fault se `root_phys` exceder o limite físico real.
- **Correção recomendada:** Documentar a pré-condição `TCR_EL1.AS == 1` (e validá-la no boot de MMU) ou parametrizar a largura máxima de PA/ASID.

### [P2-MEDIO] EL0-06 — Vazamento potencial de registradores NEON/FP e descarte silencioso de `frame.x[]` (`linhas 139–170`)
- **Problema:** `enter_el0_eret` zera `x0..x30`, mas não limpa registradores SIMD/FP (`v0..v31`, `FPCR`, `FPSR`) nem `TPIDR_EL0`, podendo expor dados residuais do kernel (ex.: chaves/buffers processados com NEON) ao espaço de usuário EL0. Além disso, `frame.x[0..30]` é silenciosamente ignorado apesar de `frame` ser passado por referência.
- **Correção recomendada:** Zerar `v0..v31` (ou desabilitar FP/SIMD via `CPACR_EL1.FPEN` sob demanda com lazy-zero) e `TPIDR_EL0` antes do `eret`; documentar explicitamente que `enter_el0_eret` é apenas para entrada inicial com GPRs zerados.

---

## 3. Alinhamento (`ELR_EL1`, `SP_EL0`), Faixa User-Space e Decodificação de `ESR_EL1` / Syscall ABI

### [OK] `build_el0_frame` e constantes `ESR_EL1` (`linhas 30–33, 61–65, 89–102`)
- `build_el0_frame` exige `user_access::is_canonical_user_addr(entry_pc)` e `(entry_pc & 3ULL) == 0ULL` (alinhamento 4 bytes), `user_access::is_canonical_user_addr(sp_el0)` e `(sp_el0 & 15ULL) == 0ULL` (alinhamento 16 bytes), zera `out.x[0..30]` e define `out.spsr_el1 = SPSR_EL0T_SAFE`.
- `is_svc0_from_el0` extrai `EC` em `[31:26]` (`ESR_EC_SVC64 == 0x15u`) e `imm16` em `[15:0]` (`== 0u`).

### [P1-ALTO] EL0-04 — Truncamento silencioso de 64 -> 32 bits no número da syscall em `extract_svc_args` (`linha 108`)
- **Problema:** `args.nr = static_cast<uint32_t>(tf.x[8]);` descarta silenciosamente os 32 bits superiores de `x8`.
- **Vetor de falha:** Um processo EL0 passando `x8 = 0x0000000100000001ULL` (valor inválido fora da ABI) será decodificado como `nr = 1` (`GIRA_SYS_WRITE`), criando *syscall number aliasing* capaz de confundir auditoria/filtros de pledge ou mascarar corrupção de registradores.
- **Correção recomendada:** Alterar `SyscallArgs::nr` para `uint64_t` ou saturar `tf.x[8] > 0xFFFFFFFFULL` para sentinela inválida (`0xFFFFFFFFu`).

### [P2-MEDIO] EL0-07 — `is_svc0_from_el0` não verifica se a origem foi efetivamente EL0 (`linhas 61–65`)
- **Problema:** Em ARMv8-A, `ESR_EL1.EC == 0x15` representa `SVC` em AArch64 independentemente do nível de exceção de origem (um `SVC` executado em EL1 também produz `EC == 0x15`).
- **Correção recomendada:** Aceitar opcionalmente `spsr_el1` (checando `is_valid_el0_spsr(spsr_el1)`) ou documentar no contrato que `is_svc0_from_el0` só deve ser chamada a partir do vetor *Lower EL using AArch64* (`VBAR_EL1 + 0x400`).

### [P2-MEDIO] EL0-08 — `build_el0_frame` sem `[[nodiscard]]` e caso de borda `sp_el0 == GIRAOS_USER_VA_MIN` (`linhas 89–102`)
- **Problema:** Sem `[[nodiscard]]`, um chamador pode ignorar o retorno `false` e usar `out` não inicializado. Além disso, `sp_el0 == GIRAOS_USER_VA_MIN` (`0x10000`) passa na validação, mas como a pilha AArch64 é *full descending*, o primeiro `stp [sp, #-16]!` acessa `0xFFF0` (dentro da região null-guard).
- **Correção recomendada:** Adicionar `[[nodiscard]]` e exigir `sp_el0 >= GIRAOS_USER_VA_MIN + GIRAOS_PAGE_SIZE` (ou ao menos `> GIRAOS_USER_VA_MIN`).

---

## 4. Verificação Binária Manual dos Opcodes AArch64 e ELF64 (`build_minimal_arm64_elf64`)

### [OK] Decodificação bit a bit dos 10 opcodes AArch64 (`linhas 248–259`) e layout ELF64 (`linhas 269–327`)
Cada instrução de 32 bits em `CODE[]` foi decodificada manualmente segundo o ARMv8-A Architecture Reference Manual:

| Linha | Opcode Hex | Campos Decodificados | Mnemonic Real | Comentário no Código | Status |
| :--- | :--- | :--- | :--- | :--- | :--- |
| 249 | `0xD2800028` | `sf=1, opc=10(MOVZ), 100101, hw=00(<<0), imm16=0x0001, Rd=8` | `movz x8, #1` (`mov x8, #1`) | `mov x8, #1` (`GIRA_SYS_WRITE`) | **OK** |
| 250 | `0xD2800020` | `sf=1, opc=10(MOVZ), 100101, hw=00(<<0), imm16=0x0001, Rd=0` | `movz x0, #1` (`mov x0, #1`) | `mov x0, #1` (`fd = 1`) | **OK** |
| 251 | `0xD2820001` | `sf=1, opc=10(MOVZ), 100101, hw=00(<<0), imm16=0x1000, Rd=1` | `movz x1, #0x1000` | `movz x1, #0x1000` | **OK** |
| 252 | `0xF2A00801` | `sf=1, opc=11(MOVK), 100101, hw=01(<<16), imm16=0x0040, Rd=1` | `movk x1, #0x40, lsl #16` (`x1 = 0x401000`) | `movk x1, #0x40, lsl #16` | **OK** |
| 253 | `0xD28001C2` | `sf=1, opc=10(MOVZ), 100101, hw=00(<<0), imm16=0x000E(14), Rd=2` | `movz x2, #14` (`mov x2, #14`) | `mov x2, #14` (`MSG_LEN`) | **OK** |
| 254 | `0xD4000001` | `top8=0xD4, opc=000, imm16=0, op2=000, LL=01` | `svc #0` | `svc #0` | **OK** |
| 255 | `0xD2800008` | `sf=1, opc=10(MOVZ), 100101, hw=00(<<0), imm16=0x0000, Rd=8` | `movz x8, #0` (`mov x8, #0`) | `mov x8, #0` (`GIRA_SYS_EXIT`) | **OK** |
| 256 | `0xD2800000` | `sf=1, opc=10(MOVZ), 100101, hw=00(<<0), imm16=0x0000, Rd=0` | `movz x0, #0` (`mov x0, #0`) | `mov x0, #0` (`status = 0`) | **OK** |
| 257 | `0xD4000001` | `top8=0xD4, opc=000, imm16=0, op2=000, LL=01` | `svc #0` | `svc #0` | **OK** |
| 258 | `0xD4200000` | `top8=0xD4, opc=001, imm16=0, op2=000, LL=00` | `brk #0` | `brk #0` | **OK** |

- **Validação ELF64 (`linhas 269–327`):** `Elf64_Ehdr` (64B, `ELFCLASS64`, `ELFDATA2LSB`, `ET_EXEC=2`, `EM_AARCH64=183`, `e_entry=0x400000`, `e_phoff=64`, `e_phentsize=56`, `e_phnum=2`), `Phdr #0` (`.text`: `PT_LOAD`, `PF_R|PF_X`, `off=0x1000`, `va=0x400000`, `sz=40`, `align=0x1000`) e `Phdr #1` (`.rodata`: `PT_LOAD`, `PF_R`, `off=0x2000`, `va=0x401000`, `sz=14`, `align=0x1000`) estão corretos, W^X e com `p_offset % p_align == p_vaddr % p_align`. Checagem de buffer (`!out_buf || out_cap < TOTAL_SIZE`, linha 263) protege contra overflow.

---

## 5. Conformidade Freestanding e `-Wall -Wextra -Werror`

### [OK] Headers freestanding e compilação limpa (`linhas 1–332`)
- Inclui apenas `<stdint.h>`, `<stddef.h>` e headers internos do repositório (`types.hpp`, `giraos_abi_v1.h`, `user_access.hpp`), sem dependências de libc/STL.
- Passa sem avisos sob `-std=c++20 -O2 -Wall -Wextra -Werror -fno-exceptions -fno-rtti -fno-threadsafe-statics -ffreestanding` e também sob `-Wconversion -Wshadow -Wsign-conversion -Wundef -Wcast-qual`.

### [P2-MEDIO] EL0-09 — Colisão de include-guard `GIRAOS_ABI_V1_H` (`linha 12`)
- **Problema:** `../../kernel/abi/giraos_abi_v1.h` compartilha o guard `#ifndef GIRAOS_ABI_V1_H` com `include/giraos_abi_v1.h`; se o header público for incluído antes de `el0_arm64.hpp`, `GIRA_SYS_WRITE`/`GIRA_SYS_EXIT` terão valores incompatíveis (`2`/`1` em vez de `1`/`0`), falhando os `static_assert` das linhas 245–246.
- **Correção recomendada:** Usar guards distintos ou unificar os headers de ABI.
