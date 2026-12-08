# GiraOS Elite — Fase 1, Rodada 3: Saídas Literais de Validação

- Repositório: `/working_dir/c_92f5e2410b3b2de0/giraos_repo`
- Data/Hora UTC: `2026-12-08T04:27:45Z`

## 1. `make verify-fase1`

Comando:
```bash
make verify-fase1
```

Exit code: `2`

Saída literal:
```text
>>> Verificando headers libc/STL proibidos em codigo freestanding...
PASS: freestanding-lint (0 headers libc/STL proibidos)
python3 tools/prod_reachability_check.py
PASS: prod-reachability-check (0 wrappers experimentais, 269 arquivos alcancaveis, 11/11 criticos COM USO REAL verificado)
INFO INCLUIDO-MAS-NUNCA-USADO (watch): arch/intel_hd5500.hpp (alerta: apenas utilitario ou via shell_v4), kernel/installer_stream64.hpp (alerta: apenas utilitario ou via shell_v4)
./build/host/v4_master_test
[GiraOS v4.0 Master Suite] PASS=72 FAIL=0
./build/host/v4_extreme_stress_test
[GiraOS v4.0 EXTREME Stress Suite] PASS=457 FAIL=0
./build/host/run_goose_tests
== Goose (instalador v2.1, cursor ocioso, bem-estar, teclado virtual)
-- Cursor ocioso (esconde apos inatividade, nunca em arraste/selecao)
-- Bem-estar (pausa, agua, refeicao; sem ser invasivo)
-- Teclado virtual (layout pt-BR, acentos mortos, navegacao, touch)
-- Instalador v2.1 (pre-verificacao, cancelamento, rollback, resumo, `instalar`)
== Cola do Goose v2.1 (goose.txt, bilhete do Gaspar, toast com acoes, video em tela cheia)
-- Cola do Goose (config goose.txt, bilhete do Gaspar, toast com acoes, video em tela cheia)
   238 verificacoes aprovadas, 0 falhas
./build/host/v42_audit_hardening_test
[GiraOS v4.2 Audit Hardening Suite] PASS=44 FAIL=0
./build/host/r2_wal_powerloss_test
[GiraOS R2-W1 WAL Power-Loss Suite] PASS=10 FAIL=0
./build/host/r2_parser_fuzz_suite
[GiraOS R2-W2 Parser Fuzz Suite] PARSERS=9 CASES=20500 CRASH=0 ASAN_UBSAN=OK
./build/host/r2_crypto_vectors_test
[GiraOS R2-W3 Crypto Vectors + GIRA-36 OneCRL] PASS=17 FAIL=0
python3 tools/design_lint.py
PASS: GiraOS Design Language 4.1 design_lint ok (space=4/8/12/16/24/32, font=12/14/16/20/24/32, blur=off, touch>=44px, cata-vento 8/8 WCAG AA min=5.21:1, edui WCAG AA/AAA ok, bayer4x4=ok, termos_externos=0)
python3 -m unittest tests.giradev_test
.............
----------------------------------------------------------------------
Ran 13 tests in 0.144s

OK
=== GiraOS v4.3-round2 VERIFY-R2 GATE PASSED (0 FAIL) ===
./build/host/r3_denylist_test
[GiraOS R3-A1 Signed RevocationDenylist Suite] PASS=80 FAIL=0
./build/host/r3_wal_hardening_test
  [R3-B1 METRIC] bytes_per_flush=87040 (85.0 KiB) | max_rate_2s=149.4 MiB/h
[GiraOS R3-B1 WAL Hardening Suite] PASS=9 FAIL=0
./build/host/r3_isl88731_host_test
[GiraOS R3-B3 ISL88731 Host Model Suite] PASS=13 FAIL=0
./build/host/r3_ring3_prep_test
[GiraOS R3-C2 Ring3/EL0 Prep Suite] PASS=11 FAIL=0
./build/host/r3_fuzz_coverage_suite --seeds=5 --iters=300 --corpus=tests/fuzz_corpus
[GiraOS R3-B2 Fuzz+Coverage Suite] PARSERS=13 SEEDS=5 CORPUS=8 CASES=17755 CRASH=0
python3 tests/r3_reachability_decoy_test.py
PASS: r3_reachability_decoy_test (modulo-isca incluido e nunca chamado foi ACUSADO corretamente)
=== GiraOS v4.4.0-round3 VERIFY-R3 GATE PASSED (0 FAIL) ===
./build/host/fase1_pmm_pf_test
[GiraOS Fase 1 PMM + PageFault Suite] PASS=303 FAIL=0
./build/host/fase1_vmm_test
=== GiraOS Fase 1 VMM (x86_64 & ARM64 + W^X) Host Tests ===
[PASS] test_x86_process_isolation_and_translate
[PASS] test_x86_hw_pte_bits_and_guard
[PASS] test_x86_wx_reject_remap_canonical_protect_unmap
[PASS] test_x86_verify_wx_invariant_red_green
[PASS] test_x86_oom_intermediate_tables_zero_leak
[PASS] test_arm64_process_isolation_and_translate
[PASS] test_arm64_hw_pte_bits_and_wx_reject
[PASS] test_arm64_verify_wx_and_pxn_red_green
[PASS] test_arm64_oom_intermediate_tables_zero_leak
=== Resultado: 9/9 passaram (0 falhas) ===
./build/host/fase1_process_elf_test
[GiraOS Fase 1 Process + ELF64 Suite] PASS=92 FAIL=0
./build/host/fase1_ring3_el0_test
=== GiraOS Fase 1 Rodada 2: Ring 3 (x86_64) & EL0 (ARM64) Tests ===
[PASS] test_x86_gdt_user_descriptors
[PASS] test_x86_star_and_sfmask_msrs
[PASS] test_x86_cve_2012_0217_sysret_rip
[PASS] test_x86_iret_frame_and_rflags_sanitization
[PASS] test_x86_minimal_elf64_validation
[PASS] test_arm64_spsr_el0_validation_and_sanitization
[PASS] test_arm64_encode_ttbr0
[PASS] test_arm64_esr_svc0_from_el0
[PASS] test_arm64_build_el0_frame_and_svc_abi
[PASS] test_arm64_minimal_elf64_validation
=== Resultado: 10/10 passaram (0 falhas) ===
./build/host/fase1_e2e_integration_test
FAIL: [6] sanitize_user_rflags(~0ULL) zera bit AC (1 << 18)
FAIL: [6] is_valid_el0_spsr(SPSR_IL_BIT) retorna false
[GiraOS Fase 1 E2E Integration Suite] PASS=71 FAIL=2
make: *** [Makefile:219: test-fase1-e2e] Error 1
```

## 2. `make -j4 test-v24`

Comando:
```bash
make -j4 test-v24
```

Exit code: `0`

Saída literal:
```text
PASS: ABI C99 strict & C++20 ok
>>> Running heap_smp_test
terminou sem crash
>>> Running slot_pool_smp_test
PASS: SlotPool SMP ok (allocs=400000, full=0, exhausted=1, livres=48/48)
>>> Running utf8_test
PASS: UTF-8 roundtrip U+0000..U+10FFFF ok (valid=1112064, rejected=2049, overlongs=5/5)
>>> Running ring3_vma_test
PASS: ring3_el0 VMA overlap/canonical/WX/ERR_FULL/TIME_MS ok
>>> Running efi_fw_security_test
PASS: T-07 efi_fw security/atomic/surrogates ok (23 bad paths rejected, 6/6 power-cut intact, emoji UTF-16 distinct)
>>> Running acpi_validation_test
PASS: T-12 ACPI checksum/bounds validation ok (rejected_tables=16, rejected_rsdp=1, rejected_sdt=1)
>>> Running ecdsa_sig_test
PASS: T-08 ECDSA P-256 + SHA-256 firmware/gpkg verification ok (0 private key material in kernel)
>>> Running fuzz_hid
PASS: T-15 fuzz_hid 1000000 entradas em 651 ms (max_sample=5125 ns, parsed=176517, rejected_fields=1, bad_long=37995)
>>> Running entropy_policy_test
PASS: T-16 entropy policy + SP 800-90B health tests ok (weak_refusals=2, health_failures=1)
>>> Running t21_data_at_rest_test
PASS: T-21 AEAD key vault + Merkle SHA-256 + OTA anti-rollback + raw CrashDump ok
>>> Running t22_net_proxy_test
PASS: T-22 tls_proxy + IPv4 reassembly + TCP SYN cookies ok
>>> Running t23_crypto_surgical_test
PASS: T-23 crypto/AML/GiraFS-CoW/Espelho/ABI-C99/types-libc/fmt_fixed1 all ok
>>> Running t25_diagnostics_test
PASS: T-25 diagnostics ok -> slots=45/48 exh=1 | pci_bar_skip=2 | hid_trunc=3 | acpi_rej=2 | dma_err=1 | heap_isr=0 | rng=nao semeado [ALERTA CRITICO: BARs PCI sem mapa MMIO]
>>> Running t19_integration_v24
[T-19 Integration] PASS=5 FAIL=0 SKIP=0
>>> Running t27_compositor_budget_test
Resolucao | Quadro (MiB) | Full-Frame (ms) | Damage 10% (ms) | Ganho
1280x720 (HD)     |   3.52 MiB |   0.792 ms      |   0.016 ms      | 48.6x
1366x768 (WXGA)   |   4.00 MiB |   0.921 ms      |   0.019 ms      | 47.9x
1920x1080 (FHD)   |   7.91 MiB |   1.754 ms      |   0.052 ms      | 33.6x
2560x1440 (QHD)   |  14.06 MiB |   3.215 ms      |   0.149 ms      | 21.6x
3840x2160 (4K)    |  31.64 MiB |   7.717 ms      |   0.303 ms      | 25.5x
PASS: T-27 compositor bandwidth budget medido nas 5 resolucoes reais (8K removido, blur=off)
>>> Running t32_iommu_test
PASS: T-32 IOMMU surface reduction ok (unbound_bm_disabled=1, bound=1)
>>> Running t33_girafs_dual_sb_test
PASS: T-33 GiraFS 64-bit total_blocks + dual alternating superblock recovery ok (gen 3 -> 2)
>>> Running v41_hardening_test
=== v41_hardening_test: PASS=50 FAIL=0 ===
>>> Running v42_audit_hardening_test
[GiraOS v4.2 Audit Hardening Suite] PASS=44 FAIL=0
>>> Running marco1
[Marco 1] 35 verificacoes aprovadas, 0 falhas
>>> Running marco2
[Marco 2 Multi-No] 30 verificacoes aprovadas, 0 falhas
>>> Running marco3
[Marco 3 v3.0] 25 verificacoes aprovadas, 0 falhas
>>> Running stack_canary_test
*** stack smashing detected ***: terminated
PASS: T-24 stack canary disparou e abortou processo filho (signal=6)
  OK [missing_log_timeout]: rc=2
  OK [truncated_boot_x86]: rc=1
  OK [kernel_panic_arm64]: rc=1
  OK [valid_boot_x86]: rc=0
PASS: T-18 qemu_verify_v22 negative/positive log tests ok (4/4)
PASS: GiraOS Design Language 4.1 design_lint ok (space=4/8/12/16/24/32, font=12/14/16/20/24/32, blur=off, touch>=44px, cata-vento 8/8 WCAG AA min=5.21:1, edui WCAG AA/AAA ok, bayer4x4=ok, termos_externos=0)
=== ALL GiraOS v4.1 HOST TESTS PASSED (0 FAIL, 0 SKIP) ===
```

## 3. `make test-tsan`

Comando:
```bash
make test-tsan
```

Exit code: `2`

Saída literal:
```text
g++ -std=c++20 -O2 -Wall -Wextra -Werror -fno-exceptions -fno-rtti -fsanitize=thread -pthread -DNT=4 tests/heap_smp_test.cpp -o build/host/heap_smp_tsan
g++ -std=c++20 -O2 -Wall -Wextra -Werror -fno-exceptions -fno-rtti -fsanitize=thread -pthread tests/slot_pool_smp_test.cpp -o build/host/slot_pool_smp_tsan
./build/host/heap_smp_tsan
FATAL: ThreadSanitizer: unexpected memory mapping 0x5cbac3f93000-0x5cbac3f94000
make: *** [Makefile:115: test-tsan] Error 66
```

## 4. Verificação freestanding syntax (`-ffreestanding -fsyntax-only`)

Comando:
```bash
g++ -std=c++20 -ffreestanding -O2 -Wall -Wextra -Werror -fno-exceptions -fno-rtti -fsyntax-only -I. -x c++ kernel/pmm.hpp kernel/vmm.hpp kernel/page_fault.hpp kernel/process.hpp arch/x86_64/ring3_x86.hpp arch/arm64/el0_arm64.hpp
```

Exit code: `0`

Saída literal:
```text
(saída vazia)
```

## 5. Verificação de toolchain ausente (cross-compile / QEMU)

Comando:
```bash
for tool in clang++ ld.lld qemu-system-x86_64 qemu-system-aarch64; do if p=$(command -v "$tool" 2>/dev/null); then echo "$tool: $p"; else echo "$tool: AUSENTE"; fi; done; command -v clang++ ld.lld qemu-system-x86_64 qemu-system-aarch64 || true
```

Exit code: `0`

Saída literal:
```text
clang++: AUSENTE
ld.lld: AUSENTE
qemu-system-x86_64: AUSENTE
qemu-system-aarch64: AUSENTE
```

## Status de Boot UEFI / QEMU e Cross-Compile

- Boot UEFI/QEMU x86_64 (`qemu-system-x86_64`): **NÃO EXECUTADO** — **PENDENTE HARDWARE/QEMU** (toolchain/emulador ausente neste ambiente).
- Boot UEFI/QEMU ARM64 (`qemu-system-aarch64`): **NÃO EXECUTADO** — **PENDENTE HARDWARE/QEMU** (toolchain/emulador ausente neste ambiente).
- Cross-compile bare-metal UEFI (`clang++` / `ld.lld`): **NÃO EXECUTADO** — **PENDENTE HARDWARE/QEMU** (se ausente acima).

## Resumo de Exit Codes

- 1. `make verify-fase1`: exit `2` (FAIL)
- 2. `make -j4 test-v24`: exit `0` (PASS)
- 3. `make test-tsan`: exit `2` (FAIL)
- 4. Verificação freestanding syntax (`-ffreestanding -fsyntax-only`): exit `0` (PASS)
- 5. Verificação de toolchain ausente (cross-compile / QEMU): exit `0` (PASS)
