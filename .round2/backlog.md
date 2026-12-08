# Backlog da Rodada 2 — GiraOS Elite (v4.2-audit -> v4.3-round2)

Data: 2026-12-07
Baseline: Commit `9814353` (GiraOS Elite v4.1 + `GiraOS-v4.1-to-v4.2-audit.patch`, 25 arquivos alterados).

## 1. Reverificação dos P0 da Rodada 1 (Concluída em Fase R0)

| ID | Trilha | Risco | Status Pós-Patch v4.2 | Evidência Literal em Host (GCC 12.2 ASan+UBSan) | Pendência Real |
|---|---|---|---|---|---|
| `GIRA-23` | 6 Hardware/Energia | **R2 (Físico)** | `CORRIGIDO EM HOST` / **`PENDENTE DE APROVAÇÃO HUMANA / VALIDAÇÃO EM HARDWARE`** | `v42_audit_hardening_test`: `PASS=44 FAIL=0` (read-back `CURRENT=0` + `INHIBIT=1`, aborta em `read_word` falho) | Bancada Dell 5558 supervisionada com termômetro externo |
| `GIRA-24` | 6 Hardware/Energia | **R2 (Físico)** | `CORRIGIDO EM HOST` / **`PENDENTE DE APROVAÇÃO HUMANA / VALIDAÇÃO EM HARDWARE`** | `v42_audit_hardening_test`: `WDTMR_ADJ=01` (44 s) verificado via read-back no BQ24735/737 | Validação de timeout hardware no CI real + comportamento ISL88731 |
| `GIRA-25` | 6 Hardware/Energia | **R2 (Físico)** | `CORRIGIDO EM HOST` / **`PENDENTE DE APROVAÇÃO HUMANA / VALIDAÇÃO EM HARDWARE`** | `v42_audit_hardening_test`: `SBS_BATTERY_STATUS (0x16)` corta em `0xD000`, teto 3S (`13050 mV`), restaura `MSR_POWER_CTL` | Leitura `MfgID`/`DevID`/`DesignVoltage` em modo read-only no Dell 5558 |
| `GIRA-27` | 10 Governança/GiraDev | **R1** | **VERIFICADO-FECHADO** | `python3 -m unittest tests.giradev_test -v`: `Ran 13 tests — OK` (`auto_promote: false`, default-approval `arch/*,kernel/*,net/*,boot/*`, `DENY` em `tests/*.py` e `build.sh`) | Nenhuma |
| `GIRA-28` | 5 Storage/WAL | **R2** | `CONECTADO EM BOOT` -> **Aprofundar na Onda 1** | `v42_audit_hardening_test` passa ciclo básico, `kernel/main.cpp` chama `attach_disk_backend()` + `recover_from_disk()` | Injeção de queda de energia em 100% dos pontos de escrita do WAL (Onda 1) + boot QEMU |
| `GIRA-29` | 1 Kernel/Memória | **R2** | **VERIFICADO-FECHADO** | `v42_audit_hardening_test`: `block_ok(n)` validado no bloco seguinte em `release_block()` e `realloc()` | Stress SMP contínuo (N2) |
| `GIRA-30` | 1 Kernel/Memória | **R2** | **VERIFICADO-FECHADO** | `v42_audit_hardening_test`: `diaglog::capture()` usa `irq_save_safe()` + `try_lock()` em ISR (`isr_dropped++`) | Validação em IRQ real QEMU |
| `GIRA-31` | 2 Boot/HAL | **R2** | `CORRIGIDO EM CÓDIGO` / **`PENDENTE DE VALIDAÇÃO EM QEMU`** | `arch/x86_64/kernel_x86.cpp:685`: limpa `PT_NX | PT_RW` em `EfiRuntimeServicesCode`; `g_tramp` protegido | Varredura de PML4 pós-AP boot em QEMU/OVMF |
| `GIRA-32` | 3 Segurança/Cripto | **R2** | **VERIFICADO-FECHADO** | `v42_audit_hardening_test`: `net/ppp.hpp` usa `fill_ephemeral()` fail-closed; `Rng::fill()` semeia jitter se `Strength::NONE` | Vetores oficiais NIST/RFC (Onda 3) |

## 2. Itens da Rodada 2 (Ondas de Implementação R3)

| ID | Onda | Trilha | Risco | Descrição | Critério de Aceite Mensurável |
|---|---|---|---|---|---|
| `R2-W1` | Onda 1 | 5 Storage/WAL | **R2** | Injeção determinística de queda de energia (torn write, falha de flush, falha parcial de banco) em 100% dos pontos de escrita do `SilentPersistStore` (`kernel/persist_journal.hpp`) | Teste `tests/r2_wal_powerloss_test.cpp` (ASan+UBSan) injeta falha em cada escrita de setor/banco; 100% das recuperações preservam estado consistente sem corrupção silenciosa; revisão adversarial em `.round2/refutacoes.md`. |
| `R2-W2` | Onda 2 | 4 Rede / 5 Storage | **R2** | Harness de fuzzing/property-testing determinístico e mutacional para TODOS os parsers de entrada não confiável: PPP, DHCP, DNS, HTTP, TLS, X.509, IPv6/NDP, FAT32/GPT, USB descriptors | `tests/r2_parser_fuzz_suite.cpp` executa milhares de entradas malformadas/mutadas por parser sob ASan+UBSan com 0 crashes, 0 OOB, 0 UB, 0 loops infinitos; qualquer bug descoberto vira teste RED->GREEN. |
| `R2-W3` | Onda 3 | 3 Segurança/Cripto | **R2** | Fechar `GIRA-36` (revogação OneCRL/denylist no `net/x509.hpp`) + suíte de vetores criptográficos oficiais (NIST FIPS 180-4 SHA-256, RFC 8439 ChaCha20-Poly1305, RFC 6070 PBKDF2-HMAC-SHA256) | `tests/r2_crypto_vectors_test.cpp` (ASan+UBSan): 100% dos vetores oficiais passam; certificado revogado na OneCRL é rejeitado com erro explícito (TDD RED->GREEN). |
| `R2-W4` | Onda 4 | 9 Simplicidade / 7 UI / 4 Rede | **R0/R1** | Fechar `GIRA-34` (gate automatizado `prod-reachability-check` + remoção dos 7 wrappers mortos de `experimental/`) e endurecer transparência de `GIRA-33` (`bt_ar3012_stack` sem transporte real) | 0 wrappers de 3 linhas fora de `experimental/`; `make prod-reachability-check` PASS (EXIT=0); `tests/v4_master_test`, `test-v4-extreme`, `test-goose` 100% verdes. |
| `R2-W5` | Onda 5 | 8 QA/CI / 10 Governança | **R0** | Gate único bloqueante `make verify-r2`, atualização fiel de `SBOM.json` (hashes SHA-256 + licenças SPDX), `CHANGELOG.md` e `docs/GAP-PROMPT-MESTRE.md` | `make verify-r2` executa lint + unit + ASan/UBSan + fuzz + crypto + WAL power-loss + reachability com EXIT=0. |

## 3. Itens Estruturais Fora do Escopo de Host (Roadmap N2/N3 com Critério de Aceite)

| ID | Trilha | Bloqueio Atual | Critério de Aceite para Fechamento |
|---|---|---|---|
| `GIRA-26` | 3 Segurança / 2 Boot | Arquitetura Ring 3 / EL0 real requer QEMU/OVMF + cross-compiler (`clang++`/`ld.lld`) | Thread Ring 3 tentando `hlt`/`msr` ou leitura de página kernel dispara `#GP`/`#PF` isolado em QEMU sem derrubar kernel. |
| `GIRA-33-HW` | 4 Rede / 6 HW | Drivers reais Wi-Fi QCA9565, BT AR3012 USB HCI, Intel HD 5500 KMS requerem silício Dell 5558 | Associação WPA2 real, pareamento BT HCI real e 60 FPS em hardware físico com log do dono. |
| `GIRA-35-CI` | 8 QA/CI | `fsck.fat -n` e compilação `BOOTX64.EFI`/`GiraOS-Setup.exe` requerem `dosfstools`, `clang++`/`ld.lld`, `mingw-w64` | Job GitHub Actions verde com logs literais. |
| `GIRA-39-A11Y` | 7 UI/UX | Leitor de tela, árvore a11y e HiDPI fracionário | N3: árvore de acessibilidade + navegação 100% teclado + leitor de tela básico. |
