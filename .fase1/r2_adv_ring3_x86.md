# Relatório de Revisão Adversarial — Ring 3 x86_64 (`arch/x86_64/ring3_x86.hpp`)

- **Fase / Rodada:** Fase 1 — Rodada 2 (Subagente Adv-2)
- **Alvo auditado:** `arch/x86_64/ring3_x86.hpp` (372 linhas) em conjunto com `arch/x86_64/kernel_x86.cpp` (GDT/TSS/ISR) e `kernel/user_access.hpp`
- **Escopo:** Matemática de `MSR_STAR` e compatibilidade com a GDT de `kernel_x86.cpp`, proteção contra CVE-2012-0217, sanitização de `RFLAGS` e `SFMASK`, riscos de `SWAPGS` / TSS `RSP0` / alinhamento de `user_rsp` / opcodes ELF64, e conformidade freestanding + `-Wall -Wextra -Werror`.

## Resumo Executivo

| Severidade | Quantidade | Achados |
| --- | :---: | --- |
| `P0-CRITICO` | 2 | Incompatibilidade total entre seletores de `ring3_x86.hpp` (`0x1B`/`0x23`/`0x28`, GDT de 7 entradas) e a GDT atual de `kernel_x86.cpp` (`gdt[5]`, TSS em `0x18`/`0x20`); `SWAPGS` em `enter_ring3_iretq` sem `SWAPGS` no stub de ISR de `kernel_x86.cpp` + `TSS.rsp[0]` zerado (crash/escalonamento imediato na 1ª IRQ/exceção de Ring 3) |
| `P1-ALTO` | 3 | `compute_sfmask()` omite `RFLAGS.NT` (bit 14 — vetor `#GP` em Ring 0 via `pushfq; popfq` + `SYSCALL` → `iretq`) e `IOPL`/`RF`; `sanitize_user_rflags()` omite `RFLAGS.AC` (bit 18 — Alignment Check / SMAP); `enter_ring3_iretq()` não valida `frame.cs`/`frame.ss`/`frame.rip`/`frame.rsp` antes de `swapgs; iretq` (vetor de confusão de GS análogo ao CVE-2012-0217) |
| `P2-MEDIO` | 3 | Vazamento de estado de registradores `FS`/`GS` e FPU/XMM do kernel em `enter_ring3_iretq()`; `setup_syscall_msrs()` não valida que `lstar_handler` é endereço canônico de kernel; `build_iret_frame()` aceita `user_rsp == GIRAOS_USER_VA_MIN` (primeiro `push` invade a null-guard) |
| `OK` | 4 | Matemática de `MSR_STAR` conforme Intel SDM Vol. 2B e descritores GDT Ring 3 bit-a-bit válidos; `is_safe_sysret_rip()` bloqueia CVE-2012-0217; opcodes x86_64 e cabeçalhos ELF64/W^X de `build_minimal_x86_elf64` verificados via `objdump`; freestanding C++20 e compilação limpa sob `-Wall -Wextra -Werror` (host e `-DGIRAOS_BARE_METAL`) |

---

## 1. Matemática de `MSR_STAR` e Compatibilidade com a GDT de `kernel_x86.cpp`

### [OK] R3X-OK1: Matemática de `MSR_STAR` e descritores GDT Ring 3 em `ring3_x86.hpp`
- **Linhas:** `arch/x86_64/ring3_x86.hpp:22-28`, `32-60`, `71-83`
- **Análise:** Conforme Intel SDM Vol. 2B (`SYSCALL` / `SYSRET` 64-bit):
  - `STAR[47:32] = 0x0008`: `SYSCALL` carrega `CS = 0x08` (`SEL_KERNEL_CS`, idx 1) e `SS = 0x08 + 8 = 0x10` (`SEL_KERNEL_DS`, idx 2).
  - `STAR[63:48] = 0x0010`: `SYSRET` 64-bit carrega `SS = (0x10 + 8) | 3 = 0x1B` (`SEL_USER_DS`, idx 3, RPL=3) e `CS = (0x10 + 16) | 3 = 0x23` (`SEL_USER_CS`, idx 4, RPL=3).
  - `make_user_code_desc() == 0x00AFFA000000FFFFULL` (`P=1, DPL=3, S=1, E=1, R=1, G=1, D=0, L=1`) e `make_user_data_desc() == 0x00CFF2000000FFFFULL` (`P=1, DPL=3, S=1, E=0, W=1, G=1, DB=1, L=0`) estão bit-a-bit corretos.

### [P0-CRITICO] R3X-01: Incompatibilidade estrutural com a GDT de `arch/x86_64/kernel_x86.cpp` (colisão direta com o descritor TSS)
- **Linhas:** `arch/x86_64/ring3_x86.hpp:15-26`, `202-209` vs. `arch/x86_64/kernel_x86.cpp:60`, `305`, `452-458`, `478`
- **Descrição:** `ring3_x86.hpp` pressupõe uma GDT de **7 entradas (`gdt[0..6]`)** com `User DS` em `idx 3 (0x18 / 0x1B)`, `User CS` em `idx 4 (0x20 / 0x23)` e `TSS` em `idx 5..6 (0x28)`. Porém, `arch/x86_64/kernel_x86.cpp` define `alignas(8) uint64_t gdt[5]` (linha 60) e `constexpr uint16_t SEL_TSS = 0x18` (linha 305), gravando o descritor de sistema TSS de 16 bytes exatamente em `pc.gdt[3]` (`0x18`) e `pc.gdt[4]` (`0x20`) (linhas 457-458).
- **Vetor de quebra:**
  1. Ao executar `enter_ring3_iretq()` (`movw $0x1B, %ds` na linha 203 ou `iretq` com `SS=0x1B, CS=0x23` na linha 226) ou `SYSRET` contra a GDT de `kernel_x86.cpp`, a CPU interpreta `pc.gdt[3]` (descritor de sistema TSS, `S=0, DPL=0`) como `SEL_USER_DS` e `pc.gdt[4]` (bits altos do endereço base do TSS) como `SEL_USER_CS`.
  2. Resultado: `#GP(0x18)` / `#GP(0x20)` imediato em Ring 0 (e Triple Fault caso `TSS.RSP0 == 0`).
- **Recomendação:** Atualizar `kernel_x86.cpp` para `uint64_t gdt[7]` com `gdt[3] = make_user_data_desc()`, `gdt[4] = make_user_code_desc()`, e mover `TSS` para `gdt[5..6]` (`SEL_TSS = 0x28`), compartilhando as constantes de `ring3_x86.hpp` (e garantindo `static_assert` de layout único).

---

## 2. Proteção contra CVE-2012-0217 (Non-Canonical `RIP` em `SYSRET` e `iretq`)

### [OK] R3X-OK2: `is_safe_sysret_rip()` bloqueia endereços não-canônicos e de kernel
- **Linhas:** `arch/x86_64/ring3_x86.hpp:96-99`, `kernel/user_access.hpp:10-12`, `kernel/abi/giraos_abi_v1.h:11-12`
- **Análise:** `is_safe_sysret_rip(rip)` delega a `user_access::is_canonical_user_addr(rip)`, exigindo `0x0000000000010000ULL <= rip <= 0x00007FFFFFFFFFFFULL`. Todos os endereços não-canônicos (`0x0000800000000000..0xFFFF7FFFFFFFFFFF`), todos os endereços de kernel (`>= 0xFFFF800000000000`) e a null-guard (`< 0x10000`) são rejeitados.

### [P1-ALTO] R3X-02: `enter_ring3_iretq()` não valida `frame.rip`, `frame.rsp`, `frame.cs` nem `frame.ss` antes de `swapgs; iretq`
- **Linhas:** `arch/x86_64/ring3_x86.hpp:188-237`
- **Descrição:** Embora `build_iret_frame()` valide `entry_rip` e `user_rsp`, `enter_ring3_iretq(cr3_phys, frame)` aceita qualquer `IretFrame` sem revalidar `is_canonical_user_addr(frame.rip)`, `is_canonical_user_addr(frame.rsp)`, `frame.cs == SEL_USER_CS` ou `frame.ss == SEL_USER_DS`.
- **Vetor de quebra:** Se um chamador passar um `IretFrame` com `frame.rip` não-canônico (ou `frame.cs`/`frame.ss` inválidos), `enter_ring3_iretq` executa `swapgs` na linha 225 (trocando `GS_BASE` para usuário) e em seguida `iretq` na linha 226 falha com `#GP` **ainda em Ring 0 com `GS_BASE` de usuário** — reproduzindo o mesmo gadget de confusão de `GS` do CVE-2012-0217. Da mesma forma, se `frame.cs == SEL_KERNEL_CS` (`0x08`), `iretq` permanece em Ring 0 com `GS_BASE` de usuário.
- **Recomendação:** Forçar `cs = SEL_USER_CS`, `ss = SEL_USER_DS` e verificar `is_canonical_user_addr(rip) && is_canonical_user_addr(rsp)` em `enter_ring3_iretq` (entrando em `cli; hlt` / panic se inválido) antes de tocar `CR3` ou `swapgs`.

---

## 3. Sanitização de `RFLAGS` e `SFMASK`

### [P1-ALTO] R3X-03: `compute_sfmask()` omite `RFLAGS.NT` (bit 14) — vetor de `#GP` em Ring 0 via `SYSCALL` → `iretq`
- **Linhas:** `arch/x86_64/ring3_x86.hpp:85-94`
- **Descrição:** `compute_sfmask()` mascara corretamente `TF` (bit 8), `IF` (bit 9), `DF` (bit 10 — evitando corrupção de `rep movs`/`stos` no kernel) e `AC` (bit 18 — SMAP), totalizando `0x40700ULL`. Contudo, **não mascara `RFLAGS.NT` (bit 14, `0x4000`)**, nem `IOPL` (`3ULL << 12`) ou `RF` (bit 16).
- **Vetor de quebra:**
  1. Código não-privilegiado em Ring 3 executa `pushfq; orq $0x4000, (%rsp); popfq` (permitido em Ring 3 pelo hardware x86_64), ativando `RFLAGS.NT = 1`.
  2. O processo invoca `SYSCALL`. Como `SFMASK` não limpa o bit 14, o handler `LSTAR` executa em Ring 0 com `NT = 1`.
  3. Qualquer caminho de retorno ou preempção que execute `iretq` com esse `RFLAGS` tenta um *hardware task switch* (inválido em Long Mode), disparando `#GP` em Ring 0 (DoS/panic imediato ou escalonamento caso ocorra após `swapgs`).
- **Recomendação:** Incluir `RFLAGS_NT` (`1ULL << 14`), `RFLAGS_IOPL_MASK` (`3ULL << 12`) e `RFLAGS_RF` (`1ULL << 16`) em `compute_sfmask()` (valor recomendado: `0x47700ULL`, mantendo `DF|IF|TF|IOPL|NT|RF|AC`).

### [P1-ALTO] R3X-04: `sanitize_user_rflags()` omite `RFLAGS.AC` (bit 18) da máscara `FORBIDDEN`
- **Linhas:** `arch/x86_64/ring3_x86.hpp:115-137`
- **Descrição:** `sanitize_user_rflags()` zera `TF` (8), `IOPL` (13:12), `NT` (14), `RES15` (15), `RF` (16), `VM` (17), `VIF` (19), `VIP` (20), `RES3` (3), `RES5` (5) e bits `63:22`, mas **pula o bit 18 (`RFLAGS_AC = 1ULL << 18`)**. O `static_assert` nas linhas 135-137 também não testa o bit 18.
- **Vetor de quebra:** `sanitize_user_rflags(~0ULL)` preserva o bit 18 (`AC=1`). Em CPUs com `CR0.AM=1`, isso provoca exceções `#AC` espúrias em Ring 3; e se o valor sanitizado for carregado antes de uma transição de saída ou em caminho com SMAP habilitado, `AC=1` desativa a proteção SMAP contra acesso acidental do kernel a páginas de usuário.
- **Recomendação:** Adicionar `constexpr uint64_t RFLAGS_AC = 1ULL << 18;` em `FORBIDDEN` (linha 128) e incluí-lo no `static_assert` da linha 135.

---

## 4. `SWAPGS`, TSS `RSP0`, Alinhamento de `user_rsp` e Opcodes ELF64

### [P0-CRITICO] R3X-05: `SWAPGS` em `enter_ring3_iretq` sem paridade no stub de ISR de `kernel_x86.cpp` e `TSS.rsp[0]` zerado
- **Linhas:** `arch/x86_64/ring3_x86.hpp:195-226` vs. `arch/x86_64/kernel_x86.cpp:135-157`, `459-461`, `479-480`
- **Descrição:** Dois defeitos críticos acoplados na transição Ring 0 ↔ Ring 3:
  1. **TSS `RSP0` zerado:** `kernel_x86.cpp:459-461` zera `pc.tss` e configura apenas `pc.tss.ist[0]`, deixando `pc.tss.rsp[0] == 0`. `ring3_x86.hpp` não oferece helper nem exigência de preenchimento de `TSS.rsp[0]`. Na primeira IRQ (timer `0x20`) ou exceção sem IST (`#PF`, `#GP`, `#UD`) disparada em Ring 3, a CPU carrega `RSP = 0` e tenta empilhar o quadro de exceção em `0xFFFFFFFFFFFFFFD8`, causando `#PF` → `#DF` / Triple Fault imediato.
  2. **Assimetria de `SWAPGS`:** `kernel_x86.cpp:479-480` inicializa `IA32_GS_BASE = &pc` e `IA32_KERNEL_GS_BASE = 0`. `enter_ring3_iretq` (linha 225) executa `swapgs`, deixando `IA32_GS_BASE = 0` em Ring 3 e `&pc` em `IA32_KERNEL_GS_BASE`. Entretanto, o stub de interrupção em `kernel_x86.cpp:135-157` **não executa `swapgs`** ao detectar entrada vinda de Ring 3 (`(CS & 3) != 0`) e lê `%gs:0` / grava `$0` em `%gs:8` diretamente com `GS_BASE == 0` (ou valor controlado pelo usuário caso `FSGSBASE` esteja ativo), causando page fault em Ring 0 ou corrupção arbitrária de memória do kernel.
- **Recomendação:** Configurar `pc.tss.rsp[0]` apontando para a pilha kernel válida da thread antes de entrar em Ring 3, e adicionar `testb $3, CS_OFF(%rsp); jz 1f; swapgs; 1:` na entrada e na saída do stub de ISR em `kernel_x86.cpp`.

### [P2-MEDIO] R3X-06: Vazamento de estado de `FS`/`GS` e FPU/XMM do kernel em `enter_ring3_iretq()`
- **Linhas:** `arch/x86_64/ring3_x86.hpp:202-226`
- **Descrição:** `enter_ring3_iretq()` limpa `ds`, `es` e todos os GPRs (`rax`..`r15`), mas não zera os seletores `fs`/`gs` (`xorl %eax, %eax; movw %ax, %fs; movw %ax, %gs` antes de `swapgs` — ou `IA32_FS_BASE = 0`) nem limpa os registradores FPU/SSE/AVX (`xmm0`..`xmm15`, `mm0`..`mm7`, `mxcsr`), podendo vazar dados residuais de operações criptográficas ou de memória do kernel para Ring 3.
- **Recomendação:** Zerar `FS_BASE` (ou garantir limpeza na troca de contexto) e inicializar/limpar estado FPU/XMM (`fninit` / `pxor` ou `xrstor` de um estado limpo) antes de `iretq`.

### [P2-MEDIO] R3X-07: `setup_syscall_msrs()` não valida `lstar_handler` canônico de kernel
- **Linhas:** `arch/x86_64/ring3_x86.hpp:180-186`
- **Descrição:** `setup_syscall_msrs(uint64_t lstar_handler)` grava `lstar_handler` diretamente em `MSR_LSTAR` sem verificar que se trata de um endereço canônico de kernel (nem que `lstar_handler != 0`). Um valor não-canônico dispara `#GP` imediato em `wrmsr`; um endereço na faixa de usuário faria `SYSCALL` executar código de usuário em Ring 0.
- **Recomendação:** Validar que `lstar_handler != 0` e não está na faixa de usuário (`(lstar_handler >> 47) == 0x1FFFFULL` se higher-half, ou ao menos endereço canônico válido) antes de `wrmsr`.

### [P2-MEDIO] R3X-08: `build_iret_frame()` aceita `user_rsp == GIRAOS_USER_VA_MIN` (`0x10000`)
- **Linhas:** `arch/x86_64/ring3_x86.hpp:144-151`
- **Descrição:** O alinhamento de 16 bytes (`(user_rsp & 0xFULL) == 0`) está correto para o ponto de entrada `_start` da ABI System V AMD64. Porém, como a pilha x86_64 cresce para baixo, aceitar `user_rsp == GIRAOS_USER_VA_MIN` (`0x10000`) faz com que o primeiro `push`/`call` escreva em `0xFFF8`, invadindo imediatamente a zona de null-guard (`< 0x10000`).
- **Recomendação:** Exigir `user_rsp >= GIRAOS_USER_VA_MIN + GIRAOS_PAGE_SIZE` (ou `user_rsp > GIRAOS_USER_VA_MIN` com margem mínima de pilha) em `build_iret_frame()`.

### [OK] R3X-OK3: Exatidão dos opcodes x86_64 e layout ELF64 W^X em `build_minimal_x86_elf64()`
- **Linhas:** `arch/x86_64/ring3_x86.hpp:263-368`
- **Análise:** Verificado via `objdump -D -b binary -m i386:x86-64 -M intel`: os 38 bytes de `kTextCode` desmontam exatamente em:
  `mov eax, 1` → `mov edi, 1` → `movabs rsi, 0x401000` → `mov edx, 0x10` → `syscall` → `mov eax, 0` → `xor edi, edi` → `syscall` → `ud2`.
  Cabeçalho ELF64 (64 bytes, `ET_EXEC`, `EM_X86_64=62`, `e_entry=0x400000`, `e_phoff=64`, `e_phentsize=56`, `e_phnum=2`), 2 segmentos `PT_LOAD` alinhados a 4 KiB e estritamente W^X (`.text` `PF_R|PF_X` em `0x400000`, `.rodata` `PF_R` em `0x401000` com `"GiraOS Ring3 OK\n"` de 16 bytes) e validação de `out_buf`/`out_cap` estão todos corretos.

---

## 5. Conformidade Freestanding e Avisos sob `-Wall -Wextra -Werror`

### [OK] R3X-OK4: Freestanding C++20 e compilação limpa (host e bare-metal)
- **Linhas:** `arch/x86_64/ring3_x86.hpp:1-373`
- **Verificação realizada:**
  - Apenas `<stdint.h>`, `<stddef.h>` e headers internos do kernel; sem libc/STL, sem exceções (`noexcept`), sem RTTI, sem alocação dinâmica.
  - Compilação testada com `g++ -std=c++20 -ffreestanding -fno-exceptions -fno-rtti -Wall -Wextra -Werror`:
    - Modo host: **0 erros, 0 avisos** (`exit=0`).
    - Modo bare-metal (`-DGIRAOS_BARE_METAL -O2`, instanciando `setup_syscall_msrs` e `enter_ring3_iretq`): **0 erros, 0 avisos** (`exit=0`).
    - Modo freestanding estrito (`-nostdinc -isystem $(g++ -print-file-name=include) -DGIRAOS_BARE_METAL`): **0 erros, 0 avisos** (`exit=0`).

---

## Prioridade de Correção Recomendada

1. **Bloqueante (`P0-CRITICO`):** Sincronizar a GDT de `kernel_x86.cpp` para 7 entradas com `TSS` em `0x28` (`R3X-01`), configurar `TSS.rsp[0]` e adicionar `SWAPGS` condicional no stub de ISR de `kernel_x86.cpp` (`R3X-05`).
2. **Alta (`P1-ALTO`):** Adicionar `RFLAGS_NT` (e `IOPL`/`RF`) em `compute_sfmask()` (`R3X-03`), adicionar `RFLAGS_AC` em `sanitize_user_rflags()` (`R3X-04`), e validar `IretFrame` dentro de `enter_ring3_iretq()` antes de `swapgs; iretq` (`R3X-02`).
3. **Média (`P2-MEDIO`):** Limpar `FS`/`GS`/FPU/XMM em `enter_ring3_iretq()` (`R3X-06`), validar `lstar_handler` em `setup_syscall_msrs()` (`R3X-07`), e endurecer limite inferior de `user_rsp` em `build_iret_frame()` (`R3X-08`).
