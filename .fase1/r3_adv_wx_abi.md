# Auditoria Transversal W^X, ABI e Freestanding — Fase 1, Rodada 3 (Adv-3)

- **Escopo auditado (6 headers novos da Fase 1):**
  - `kernel/pmm.hpp`
  - `kernel/vmm.hpp`
  - `kernel/page_fault.hpp`
  - `kernel/process.hpp`
  - `arch/x86_64/ring3_x86.hpp`
  - `arch/arm64/el0_arm64.hpp`
- **Validação de build e lint executada em disco:**
  - `make freestanding-lint` -> **`PASS` (`EXIT 0`, 0 headers libc/STL proibidos)**
  - `g++ -std=c++20 -O2 -Wall -Wextra -Werror -fno-exceptions -fno-rtti -fno-threadsafe-statics -ffreestanding -x c++ -fsyntax-only -I. <header>` -> **6/6 `EXIT 0` (0 erros, 0 avisos)**
- **Veredicto geral da verificação de correções P0/P1 (R1 + R2):**
  - **Aplicadas e verificadas em disco:** 10 itens (`PMM overflow`, `VMM-05`, `VMM-06`, `PF-01`, `PF-02`, `Process e_entry PF_X`, `Process get_snapshot`, `Process stack collision`, `Process ASID`, `R3X SFMASK NT+AC`, `EL0 x8 no-aliasing`)
  - **NÃO aplicadas (abertas em disco):** **3 itens `P0-CRITICO`** e **1 item `P1-ALTO`** nos caminhos bare-metal/validação de `ring3_x86.hpp` e `el0_arm64.hpp` (mais 1 risco residual `P1-ALTO` em `FaultStats`).

---

## 1. Matriz de Verificação de Correções P0/P1 das Rodadas 1 e 2 (Código em Disco)

| ID / Item | Arquivo e Linhas | Status em Disco | Evidência Verificada |
| :--- | :--- | :--- | :--- |
| **PMM overflow (L260)** | `kernel/pmm.hpp:267–276` | `OK` (Aplicado) | Guarda `if (pieces[p].start > U64_MAX - (PAGE_SIZE - 1)) continue;` (linhas 268–270) impede wraparound ao alinhar `pieces[p].start`; checagens adicionais de overflow presentes em `init_raw` (linhas 50–75) e `init_from_boot_info` (linhas 166–230). |
| **VMM-05 (ARM64 TTBR0/TTBR1)** | `kernel/vmm.hpp:134–143` | `OK` (Aplicado) | `detail::is_canonical_addr` para `Arch::ARM64` exige `const uint64_t top16 = vaddr >> 48; return top16 == 0ULL;` (linhas 141–142), bloqueando endereços `0xFFFF...` (TTBR1) em `VmmSpace` de raiz única (TTBR0). |
| **VMM-06 (`PERM_GUARD` leak)** | `kernel/vmm.hpp:743–753` | `OK` (Aplicado) | `destroy_level` usa `if (free_mapped_frames && is_leaf_occupied(entry))` (linha 745), cobrindo `is_leaf_present || is_leaf_guard` (linha 538) e liberando `frame_phys` quando não-nulo. |
| **PF-01 (FixupTable lock-free)** | `kernel/page_fault.hpp:214–282, 316–342` | `OK` (Aplicado) | `FixupTable::lookup()` (linhas 249–260) é 100% *lock-free* com `__atomic_load_n(..., __ATOMIC_ACQUIRE)` sem `IrqSpinGuard`; `seal()`/`is_sealed()`, `[[nodiscard]]` e bloqueio de `fault_pc == fixup_pc` adicionados; Regra 2 (linhas 326–329) restringe fixup a `access != EXEC && !is_guard_page && fault_addr <= GIRAOS_USER_VA_MAX`. |
| **PF-02 (ARM64 FSC + FnV + EC)** | `kernel/page_fault.hpp:173–196` | `OK` (Aplicado) | `EC` inválido (linha 176) e `FnV` bit 10 (linhas 179–182) marcam `reserved_bit = true` (`KERNEL_PANIC`); `FSC` `0x08..0x0B` (Access Flag), `0x21` (Alignment) e `0x11` (Tag Check) marcam `present = true` (nunca disparam `demand_pager`); `0x00..0x03`, `0x10`, `0x14..0x17`, `0x30` marcam `reserved_bit = true`. |
| **Process `e_entry` em `PF_X`** | `kernel/process.hpp:136, 147–155` | `OK` (Aplicado) | Pré-validação em `create_from_elf64` exige `summary.entry` dentro de `[seg.vaddr, seg.vaddr + seg.memsz)` de um segmento `PT_LOAD` com `PF_X`, rejeitando com `ERR_INVALID_ELF` caso contrário. |
| **Process `get_snapshot`** | `kernel/process.hpp:469–505` | `OK` (Aplicado) | `ProcessSnapshot` + `get_snapshot(pid, out)` copiam todos os metadados sob `IrqSpinGuard(lock_)`, eliminando risco de UAF/race em leitores SMP (com aviso explícito em `get()` na linha 507). |
| **Process stack collision** | `kernel/process.hpp:133–146` | `OK` (Aplicado) | Rejeita qualquer `PT_LOAD` que sobreponha `[pre_guard_va, pre_stack_top)` antes de alocar recursos (`!(seg_hi < pre_guard_va || seg_lo >= pre_stack_top)`). |
| **Process ASID** | `kernel/process.hpp:51, 99, 287, 602–620` | `OK` (Aplicado) | `alloc_asid_locked()` aloca ASID de 16 bits não-nulo sem colisão com slots ativos em `procs_[]`. |
| **R3X `SFMASK` (`NT` + `AC`)** | `arch/x86_64/ring3_x86.hpp:86–97` | `OK` (Aplicado) | `compute_sfmask()` mascara `TF | IF | DF | IOPL | NT | RF | AC == 0x57700ULL`, validado em tempo de compilação pelo `static_assert` da linha 97. |
| **R3X `enter_ring3_iretq` validation** | `arch/x86_64/ring3_x86.hpp:191–240` | **`P0-CRITICO` (NÃO APLICADO)** | `enter_ring3_iretq` sanitiza `rflags` (linha 194) e executa `cli` antes de `swapgs` (linha 200), mas **não valida** `frame.cs == SEL_USER_CS`, `frame.ss == SEL_USER_DS`, `is_canonical_user_addr(frame.rip)`, `is_canonical_user_addr(frame.rsp)` (alinhado 16B) nem alinhamento/faixa de `cr3_phys`. Um `frame.cs` com RPL=0 retorna em Ring 0; `rip` não-canônico causa `#GP` em Ring 0 após `swapgs`. |
| **EL0 `x8` no-aliasing** | `arch/arm64/el0_arm64.hpp:108` | `OK` (Aplicado) | `args.nr = (tf.x[8] > 0xFFFFFFFFULL) ? 0xFFFFFFFFu : static_cast<uint32_t>(tf.x[8]);` elimina truncamento silencioso e *syscall aliasing*. |
| **EL0 `enter_el0_eret` DAIF** | `arch/arm64/el0_arm64.hpp:125–176` | **`P0-CRITICO` (NÃO APLICADO)** | `enter_el0_eret` **ainda não executa `msr daifset, #0xf`** antes de escrever `TTBR0_EL1`, `SP_EL0`, `ELR_EL1`, `SPSR_EL1` e zerar `x0..x30`. Uma IRQ/FIQ nessa janela sobrescreve `ELR_EL1`/`SPSR_EL1` em hardware e pode retornar em EL1h ou corromper o `eret`. |
| **EL0 `enter_el0_eret` validation** | `arch/arm64/el0_arm64.hpp:125–138` | **`P0-CRITICO` (NÃO APLICADO)** | `enter_el0_eret` sanitiza `spsr_el1` (linha 126), mas **não valida** `ttbr0_val` (aceita `0`/desalinhado), `frame.elr_el1` (canônico user + 4B) nem `frame.sp_el0` (canônico user + 16B) antes de `msr` + `eret`. |
| **EL0 `SPSR` whitelist (`is_valid_el0_spsr`)** | `arch/arm64/el0_arm64.hpp:47–49` | **`P1-ALTO` (NÃO APLICADO)** | `is_valid_el0_spsr` ainda verifica apenas `(spsr & 0x1FULL) == 0ULL && (spsr & (0xFULL << 6)) == 0ULL`, aceitando `SPSR_IL_BIT` (bit 20), `SPSR_SS_BIT` (bit 21), `PAN`, `UAO`, `ALLINT` e `RES0` `[63:32]`. Deve exigir `(spsr & ~SPSR_NZCV_MASK) == 0ULL` para alinhar com `sanitize_spsr_el0` (linha 43). |

---

## 2. Auditoria Transversal da Invariante W^X

### [OK] Invariante W^X consistente ponta a ponta nos 6 módulos da Fase 1
- **`kernel/vmm.hpp` (linhas 145–147, 251–253, 372–374, 571–625, 794–821):** Rejeita `PERM_WRITE | PERM_EXEC` (`Status::ERR_WX`) em `map_page` e `protect_page`; em x86_64 toda página sem `PERM_EXEC` recebe `X86_NX` e toda executável limpa `X86_RW`; em ARM64 toda página user recebe `A64_PXN`, toda página kernel recebe `A64_UXN`, e páginas executáveis são estritamente Read-Only (`A64_AP_EL0_RO` / `A64_AP_EL1_RO`); `verify_wx_invariant()` audita todas as folhas L3/PT.
- **`kernel/page_fault.hpp` (linhas 318–323, 394–405):** Violações `EXEC` em páginas presentes/NX são classificadas como `FaultReason::WX_VIOLATION` tanto em modo usuário (`KILL_USER_PROCESS` + `GIRA_EPERM`) quanto em modo kernel (`KERNEL_PANIC` + incremento de `wx_violations`).
- **`kernel/process.hpp` (linhas 118–120, 183–193, 278–283):** Valida ELF64 via `elf_validate.hpp`, verifica `PF_W | PF_X` por segmento, garante `e_entry` em segmento `PF_X` e executa `slot->vmm.verify_wx_invariant()` obrigatoriamente antes do commit do processo.
- **`arch/x86_64/ring3_x86.hpp` (linhas 336–360) e `arch/arm64/el0_arm64.hpp` (linhas 294–314):** Ambos os construtores de ELF64 mínimo geram dois `PT_LOAD` distintos alinhados a `0x1000` (`.text` com `PF_R | PF_X` e `.rodata` com `PF_R`), sem nenhuma página RWX.

---

## 3. Conformidade Freestanding e `-Wall -Wextra -Werror`

### [OK] `make freestanding-lint` e compilação estrita dos 6 headers
- `make freestanding-lint` retornou `PASS: freestanding-lint (0 headers libc/STL proibidos)` (`EXIT 0`).
- Todos os 6 headers compilaram sem erros nem avisos (`EXIT 0`) com:
  `g++ -std=c++20 -O2 -Wall -Wextra -Werror -fno-exceptions -fno-rtti -fno-threadsafe-statics -ffreestanding -x c++ -fsyntax-only -I. <arquivo>`

---

## 4. Riscos Residuais Abertos para a Fase 2

1. **`P0-CRITICO` — Hardening bare-metal pendente em `enter_ring3_iretq` (`arch/x86_64/ring3_x86.hpp:191–240`) e `enter_el0_eret` (`arch/arm64/el0_arm64.hpp:125–176`):**
   - Aplicar antes do primeiro boot Ring 3 / EL0 real: `msr daifset, #0xf` em ARM64 e validação defensiva de `cs`/`ss`/`rip`/`rsp`/`cr3_phys` (x86_64) e `ttbr0_val`/`elr_el1`/`sp_el0` (ARM64).
2. **`P1-ALTO` — Divergência e colisão de include-guard entre `include/giraos_abi_v1.h` e `kernel/abi/giraos_abi_v1.h`:**
   - Ambos definem `#ifndef GIRAOS_ABI_V1_H`, mas possuem números de syscall incompatíveis (`GIRA_SYS_EXIT=1, GIRA_SYS_WRITE=2` em `include/giraos_abi_v1.h:16–17` vs `GIRA_SYS_EXIT=0, GIRA_SYS_WRITE=1` em `kernel/abi/giraos_abi_v1.h:16–17`) e códigos de erro distintos (`GIRA_ERR_FAULT=-3` vs `GIRA_EFAULT=-14`). Na Fase 2, ao compilar binários de userspace contra o SDK público `include/giraos_abi_v1.h`, haverá quebra silenciosa de ABI com o kernel (`kernel/process.hpp`, `ring3_x86.hpp`, `el0_arm64.hpp`). É obrigatório unificar ambos em uma única fonte de verdade antes do userspace da Fase 2.
3. **`P1-ALTO` — `is_valid_el0_spsr` (`arch/arm64/el0_arm64.hpp:47–49`) e `FaultStats` (`kernel/page_fault.hpp:61–87`):**
   - Alinhar `is_valid_el0_spsr` à whitelist `SPSR_NZCV_MASK`; encapsular campos de `FaultStats` para evitar leituras diretas não-atômicas (UB/TSAN) e adicionar `alignas(64)` + contador `resolved_faults`.
4. **`P1-ALTO` — Ausência de QEMU (`qemu-system-x86_64`, `qemu-system-aarch64`) e OVMF/EDK2 no ambiente atual:**
   - Nenhum binário QEMU ou firmware OVMF está disponível neste ambiente (`which` retornou vazio). Consequentemente, os blocos `#if defined(GIRAOS_BARE_METAL)` (`setup_syscall_msrs`, `enter_ring3_iretq`, `enter_el0_eret`) ainda não passaram por validação de execução real em emulador ou hardware — obrigatória na entrada da Fase 2.
5. **`P2-MEDIO` — Limpeza de estado vetorial/FPU na transição para usuário:**
   - `enter_ring3_iretq` (x86_64) não limpa `xmm0..15`/MXCSR/FS/GS e `enter_el0_eret` (ARM64) não limpa `v0..v31`/FPCR/FPSR/TPIDR_EL0, representando vetor residual de vazamento de dados do kernel para Ring 3/EL0.
6. **`P2-MEDIO` — Assimetria de 47 vs 48 bits em ARM64 (`VmmSpace` vs `user_access`):**
   - `vmm::detail::is_canonical_addr(Arch::ARM64, vaddr)` aceita 48 bits (`vaddr >> 48 == 0`), enquanto `user_access::is_canonical_user_addr` impõe 47 bits (`<= 0x00007FFFFFFFFFFFULL`). Padronizar `TCR_EL1.T0SZ = 17` (47 bits) ou parametrizar `GIRAOS_USER_VA_MAX` por arquitetura na Fase 2, bem como garantir `TCR_EL1.AS == 1` para ASID de 16 bits.
7. **`P2-MEDIO` — Validação de faixa de kernel em `FixupTable::register_fixup` (`kernel/page_fault.hpp:215`):**
   - Em builds `GIRAOS_BARE_METAL`, exigir `fault_pc > GIRAOS_USER_VA_MAX && fixup_pc > GIRAOS_USER_VA_MAX` para impedir registro acidental de `fixup_pc` em espaço de usuário.
