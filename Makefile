# GiraOS Elite v4.1 — Build modular e paralelo para testes de host, lint freestanding e sanitizadores
# Reduz ciclo incremental compilando unidades separadas em build/host/ com make -j.

CXX      ?= g++
CC       ?= gcc
CXXFLAGS := -std=c++20 -O2 -Wall -Wextra -Werror -fno-exceptions -fno-rtti -MMD -MP
ASAN     := -fsanitize=address,undefined -fno-sanitize-recover=undefined
TSAN     := -fsanitize=thread
BUILD    := build/host

# Dependencias de header geradas por -MMD -MP: tocar um header recompila quem o inclui.
-include $(wildcard $(BUILD)/*.d)

TESTS_ASAN := \
	heap_smp_test \
	slot_pool_smp_test \
	utf8_test \
	ring3_vma_test \
	efi_fw_security_test \
	acpi_validation_test \
	ecdsa_sig_test \
	fuzz_hid \
	entropy_policy_test \
	t21_data_at_rest_test \
	t22_net_proxy_test \
	t23_crypto_surgical_test \
	t25_diagnostics_test \
	t19_integration_v24 \
	t27_compositor_budget_test \
	t32_iommu_test \
	t33_girafs_dual_sb_test \
	v41_hardening_test \
	v42_audit_hardening_test

MARCOS := marco1 marco2 marco3

.PHONY: all freestanding-lint test-v24 test-v4 test-v4-extreme test-tsan test-goose clean abi-check

all: freestanding-lint test-v24 test-v4 test-v4-extreme verify-ring3-smoke

freestanding-lint:
	@echo ">>> Verificando headers libc/STL proibidos em codigo freestanding..."
	@if find include kernel arch net ui boot -path 'arch/host' -prune -o -type f \( -name '*.h' -o -name '*.hpp' -o -name '*.c' -o -name '*.cpp' \) -print0 | xargs -0 grep -nE '#include[[:space:]]*<(string\.h|cstring|stdio\.h|cstdio|stdlib\.h|cstdlib|math\.h|cmath|time\.h|ctime|assert\.h|cassert|vector|string|iostream|fstream|memory|algorithm|thread|mutex)>'; then \
		echo "FAIL: Header libc/STL proibido encontrado em codigo freestanding!"; \
		exit 1; \
	fi
	@echo "PASS: freestanding-lint (0 headers libc/STL proibidos)"
	@echo ">>> Verificando sintaxe freestanding C++20 (kernel/main.cpp arch/x86_64/kernel_x86.cpp)..."
	$(CXX) -std=c++20 -ffreestanding -Wall -Wextra -Werror -fsyntax-only kernel/main.cpp arch/x86_64/kernel_x86.cpp
	@echo "PASS: freestanding-lint (sintaxe C++20 freestanding ok)"
	@echo ">>> Verificando que o kernel nunca executa 'syscall' em Ring 0 (P2-9 seg)..."
	@if grep -rnE '^[[:space:]]*syscall[[:space:]]*(;|#|$$)' kernel arch/x86_64 arch/arm64 --include='*.cpp' --include='*.hpp' | grep -v 'ring3_x86.hpp'; then \
		echo "FAIL: instrucao 'syscall' fora do payload Ring 3 (o swapgs do tratador LSTAR assume que o kernel nunca executa syscall)!"; \
		exit 1; \
	fi
	@if grep -rn '"syscall"' kernel arch/x86_64 arch/arm64 --include='*.cpp' --include='*.hpp' | grep -v 'ring3_x86.hpp'; then \
		echo "FAIL: string 'syscall' em asm fora do payload Ring 3!"; \
		exit 1; \
	fi
	@if grep -rn '0x0F, 0x05\|0x0f, 0x05' kernel arch --include='*.cpp' --include='*.hpp' | grep -v 'ring3_x86.hpp'; then \
		echo "FAIL: bytes 0F 05 (syscall) fora do payload Ring 3!"; \
		exit 1; \
	fi
	@echo "PASS: freestanding-lint (nenhum 'syscall' fora do payload Ring 3)"

$(BUILD):
	@mkdir -p $(BUILD)

$(BUILD)/runtime.o: kernel/runtime.cpp | $(BUILD)
	$(CXX) $(CXXFLAGS) $(ASAN) -c $< -o $@

$(BUILD)/heap_smp_test: tests/heap_smp_test.cpp | $(BUILD)
	$(CXX) $(CXXFLAGS) $(ASAN) -pthread -DNT=4 $< -o $@

$(BUILD)/slot_pool_smp_test: tests/slot_pool_smp_test.cpp | $(BUILD)
	$(CXX) $(CXXFLAGS) $(ASAN) -pthread $< -o $@

$(BUILD)/%: tests/%.cpp | $(BUILD)
	$(CXX) $(CXXFLAGS) $(ASAN) $< -o $@

$(BUILD)/stack_canary_test: tests/stack_canary_test.cpp | $(BUILD)
	$(CXX) -std=c++20 -O1 -fstack-protector-strong -Wall -Wextra -Werror -fno-exceptions -fno-rtti -MMD -MP $< -o $@

$(BUILD)/marco1: tests/run_marco1_tests.cpp tests/marco1_tests.hpp $(BUILD)/runtime.o | $(BUILD)
	$(CXX) $(CXXFLAGS) $(ASAN) $< $(BUILD)/runtime.o -o $@

$(BUILD)/marco2: tests/run_marco2_tests.cpp tests/marco2_multinode_tests.hpp $(BUILD)/runtime.o | $(BUILD)
	$(CXX) $(CXXFLAGS) $(ASAN) $< $(BUILD)/runtime.o -o $@

$(BUILD)/marco3: tests/run_marco3_tests.cpp tests/marco3_v30_tests.hpp $(BUILD)/runtime.o | $(BUILD)
	$(CXX) $(CXXFLAGS) $(ASAN) $< $(BUILD)/runtime.o -o $@

abi-check:
	@echo '#include "include/giraos_abi_v1.h"' | $(CC) -std=c99 -pedantic-errors -Wall -Wextra -Werror -x c - -fsyntax-only
	@printf '#include "include/types.hpp"\n#include "include/giraos_abi_v1.h"\n' | $(CXX) -std=c++20 -Wall -Wextra -Werror -x c++ - -fsyntax-only
	@echo "PASS: ABI C99 strict & C++20 ok"

test-v24: abi-check $(addprefix $(BUILD)/,$(TESTS_ASAN)) $(addprefix $(BUILD)/,$(MARCOS)) $(BUILD)/stack_canary_test
	@for t in $(TESTS_ASAN) $(MARCOS) stack_canary_test; do \
		echo ">>> Running $$t"; \
		./$(BUILD)/$$t || exit 1; \
	done
	@python3 tests/test_qemu_verify_negative.py
	@python3 tools/design_lint.py
	@echo "=== ALL GiraOS v4.1 HOST TESTS PASSED (0 FAIL, 0 SKIP) ==="

clean:
	rm -rf $(BUILD)

$(BUILD)/v4_master_test: tests/v4_master_test.cpp | $(BUILD)
	$(CXX) $(CXXFLAGS) $(ASAN) $< -o $@

test-v4: $(BUILD)/v4_master_test
	./$(BUILD)/v4_master_test

$(BUILD)/v4_extreme_stress_test: tests/v4_extreme_stress_test.cpp | $(BUILD)
	$(CXX) $(CXXFLAGS) $(ASAN) $< -o $@

test-v4-extreme: $(BUILD)/v4_extreme_stress_test
	./$(BUILD)/v4_extreme_stress_test

$(BUILD)/run_goose_tests: tests/run_goose_tests.cpp | $(BUILD)
	$(CXX) $(CXXFLAGS) $(ASAN) -I. $< -o $@

test-goose: $(BUILD)/run_goose_tests
	./$(BUILD)/run_goose_tests

$(BUILD)/heap_smp_tsan: tests/heap_smp_test.cpp | $(BUILD)
	$(CXX) $(CXXFLAGS) $(TSAN) -pthread -DNT=4 $< -o $@

$(BUILD)/slot_pool_smp_tsan: tests/slot_pool_smp_test.cpp | $(BUILD)
	$(CXX) $(CXXFLAGS) $(TSAN) -pthread $< -o $@

test-tsan: $(BUILD)/heap_smp_tsan $(BUILD)/slot_pool_smp_tsan
	./$(BUILD)/heap_smp_tsan
	./$(BUILD)/slot_pool_smp_tsan

# === Rodada 2: Gates bloqueantes (R2-W1..W5) ===
prod-reachability-check:
	python3 tools/prod_reachability_check.py

$(BUILD)/v42_audit_hardening_test: tests/v42_audit_hardening_test.cpp | $(BUILD)
	$(CXX) $(CXXFLAGS) $(ASAN) -I. $< -o $@

test-v42-audit: $(BUILD)/v42_audit_hardening_test
	./$(BUILD)/v42_audit_hardening_test

$(BUILD)/r2_wal_powerloss_test: tests/r2_wal_powerloss_test.cpp | $(BUILD)
	$(CXX) $(CXXFLAGS) $(ASAN) -I. $< -o $@

test-r2-wal: $(BUILD)/r2_wal_powerloss_test
	./$(BUILD)/r2_wal_powerloss_test

$(BUILD)/r2_parser_fuzz_suite: tests/r2_parser_fuzz_suite.cpp | $(BUILD)
	$(CXX) $(CXXFLAGS) $(ASAN) -I. $< -o $@

test-r2-fuzz: $(BUILD)/r2_parser_fuzz_suite
	./$(BUILD)/r2_parser_fuzz_suite

$(BUILD)/r2_crypto_vectors_test: tests/r2_crypto_vectors_test.cpp | $(BUILD)
	$(CXX) $(CXXFLAGS) $(ASAN) -I. $< -o $@

test-r2-crypto: $(BUILD)/r2_crypto_vectors_test
	./$(BUILD)/r2_crypto_vectors_test

verify-r2: freestanding-lint prod-reachability-check test-v4 test-v4-extreme test-goose test-v42-audit test-r2-wal test-r2-fuzz test-r2-crypto
	python3 tools/design_lint.py
	python3 -m unittest tests.giradev_test
	@echo "=== GiraOS v4.3-round2 VERIFY-R2 GATE PASSED (0 FAIL) ==="

# === Rodada 3: Gates bloqueantes (R3-A1..C2) ===
$(BUILD)/r3_denylist_test: tests/r3_denylist_test.cpp | $(BUILD)
	$(CXX) $(CXXFLAGS) $(ASAN) -I. $< -o $@

test-r3-denylist: $(BUILD)/r3_denylist_test
	./$(BUILD)/r3_denylist_test

$(BUILD)/r3_wal_hardening_test: tests/r3_wal_hardening_test.cpp | $(BUILD)
	$(CXX) $(CXXFLAGS) $(ASAN) -I. $< -o $@

test-r3-wal: $(BUILD)/r3_wal_hardening_test
	./$(BUILD)/r3_wal_hardening_test

$(BUILD)/r3_isl88731_host_test: tests/r3_isl88731_host_test.cpp | $(BUILD)
	$(CXX) $(CXXFLAGS) $(ASAN) -I. $< -o $@

test-r3-isl88731: $(BUILD)/r3_isl88731_host_test
	./$(BUILD)/r3_isl88731_host_test

$(BUILD)/r3_ring3_prep_test: tests/r3_ring3_prep_test.cpp | $(BUILD)
	$(CXX) $(CXXFLAGS) $(ASAN) -I. $< -o $@

test-r3-ring3-prep: $(BUILD)/r3_ring3_prep_test
	./$(BUILD)/r3_ring3_prep_test

$(BUILD)/r3_fuzz_coverage_suite: tests/r3_fuzz_coverage_suite.cpp | $(BUILD)
	$(CXX) $(CXXFLAGS) $(ASAN) -I. $< -o $@

test-r3-fuzz: $(BUILD)/r3_fuzz_coverage_suite
	./$(BUILD)/r3_fuzz_coverage_suite --seeds=5 --iters=300 --corpus=tests/fuzz_corpus

test-r3-decoy:
	python3 tests/r3_reachability_decoy_test.py

verify-r3: verify-r2 test-r3-denylist test-r3-wal test-r3-isl88731 test-r3-ring3-prep test-r3-fuzz test-r3-decoy
	@echo "=== GiraOS v4.4.0-round3 VERIFY-R3 GATE PASSED (0 FAIL) ==="

# === Fase 1: Gates bloqueantes (PMM, VMM, Page Fault, Process/ELF, Ring 3/EL0, E2E) ===
.PHONY: test-fase1-pmm-pf test-fase1-vmm test-fase1-process test-fase1-ring3 test-fase1-e2e verify-fase1

$(BUILD)/fase1_pmm_pf_test: tests/fase1_pmm_pf_test.cpp | $(BUILD)
	$(CXX) $(CXXFLAGS) $(ASAN) -I. $< -o $@

test-fase1-pmm-pf: $(BUILD)/fase1_pmm_pf_test
	./$(BUILD)/fase1_pmm_pf_test

$(BUILD)/fase1_vmm_test: tests/fase1_vmm_test.cpp | $(BUILD)
	$(CXX) $(CXXFLAGS) $(ASAN) -I. $< -o $@

test-fase1-vmm: $(BUILD)/fase1_vmm_test
	./$(BUILD)/fase1_vmm_test

$(BUILD)/fase1_process_elf_test: tests/fase1_process_elf_test.cpp | $(BUILD)
	$(CXX) $(CXXFLAGS) $(ASAN) -I. $< -o $@

test-fase1-process: $(BUILD)/fase1_process_elf_test
	./$(BUILD)/fase1_process_elf_test

$(BUILD)/fase1_ring3_el0_test: tests/fase1_ring3_el0_test.cpp | $(BUILD)
	$(CXX) $(CXXFLAGS) $(ASAN) -I. $< -o $@

test-fase1-ring3: $(BUILD)/fase1_ring3_el0_test
	./$(BUILD)/fase1_ring3_el0_test

$(BUILD)/fase1_e2e_integration_test: tests/fase1_e2e_integration_test.cpp | $(BUILD)
	$(CXX) $(CXXFLAGS) $(ASAN) -I. $< -o $@

test-fase1-e2e: $(BUILD)/fase1_e2e_integration_test
	./$(BUILD)/fase1_e2e_integration_test

# === Fase 2: testes ARCH-01/ARCH-02/ABI (fora do gate ate a rodada 2) ===
.PHONY: test-fase2-abi test-fase2-arch01 test-fase2-arch02 test-fase2-p1a test-fase2-p1b test-fase2-dedup verify-fase2

$(BUILD)/fase1_abi_test: tests/fase1_abi_test.cpp | $(BUILD)
	$(CXX) $(CXXFLAGS) $(ASAN) -I. $< -o $@

test-fase2-abi: $(BUILD)/fase1_abi_test
	./$(BUILD)/fase1_abi_test

$(BUILD)/fase1_arch01_test: tests/fase1_arch01_test.cpp | $(BUILD)
	$(CXX) $(CXXFLAGS) $(ASAN) -I. $< -o $@

test-fase2-arch01: $(BUILD)/fase1_arch01_test
	./$(BUILD)/fase1_arch01_test

$(BUILD)/fase1_arch02_test: tests/fase1_arch02_test.cpp | $(BUILD)
	$(CXX) $(CXXFLAGS) $(ASAN) -I. $< -o $@

test-fase2-arch02: $(BUILD)/fase1_arch02_test
	./$(BUILD)/fase1_arch02_test

$(BUILD)/fase1_p1a_test: tests/fase1_p1a_test.cpp | $(BUILD)
	$(CXX) $(CXXFLAGS) $(ASAN) -I. $< -o $@

test-fase2-p1a: $(BUILD)/fase1_p1a_test
	./$(BUILD)/fase1_p1a_test

$(BUILD)/fase1_p1b_test: tests/fase1_p1b_test.cpp | $(BUILD)
	$(CXX) $(CXXFLAGS) $(ASAN) -I. $< -o $@

test-fase2-p1b: $(BUILD)/fase1_p1b_test
	./$(BUILD)/fase1_p1b_test

$(BUILD)/fase2_dedup_test: tests/fase2_dedup_test.cpp arch/host/hal_host.cpp | $(BUILD)
	$(CXX) $(CXXFLAGS) $(ASAN) -I. tests/fase2_dedup_test.cpp arch/host/hal_host.cpp -o $@

test-fase2-dedup: $(BUILD)/fase2_dedup_test
	./$(BUILD)/fase2_dedup_test

test-win-setup: $(BUILD)/windows_setup_host_test
	./$(BUILD)/windows_setup_host_test

$(BUILD)/windows_setup_host_test: tests/windows_setup_host_test.cpp tools/windows_setup/analise.hpp | $(BUILD)
	$(CXX) -std=c++20 -O2 -Wall -Wextra -Werror -fno-exceptions -fno-rtti -MMD -MP -fsanitize=address,undefined -fno-sanitize-recover=undefined -I. tests/windows_setup_host_test.cpp -o $@

verify-fase2: test-fase2-abi test-fase2-arch01 test-fase2-arch02 test-fase2-p1a test-fase2-p1b test-fase2-dedup test-win-setup
	@echo "=== GiraOS v4.5.0-fase2 VERIFY-FASE2 GATE PASSED (0 FAIL) ==="

# === GiraLink L1: agente plug-and-play (passos 0-11 + A/B) ===
# Um teste host por passo, no padrao dos demais. O teste de integracao
# (passo 11) e dirigido pelo driver Python (operador) contra o binario
# do aparelho; o Python precisa de `cryptography` (H9: dependencia
# declarada — venv em /home/hatch/.venv-l1, ou L1_PYTHON=... para outro
# interpretador com `cryptography` instalada; sem ela o alvo falha).
# Correcoes L1 (H6): test-giralink-corrections (um caso por achado dos
# criticos) e test-giralink-transport (HttpMailboxTransport real contra o
# roteador virtual) entram no gate verify-giralink.
.PHONY: test-giralink-roots test-giralink-fsm test-giralink-identity test-giralink-sealed \
	test-giralink-mailbox test-giralink-pairing test-giralink-jobs test-giralink-audit \
	test-giralink-chunks test-giralink-screenshot test-giralink-status test-giralink-ab \
	test-giralink-integration test-giralink-corrections test-giralink-transport verify-giralink

$(BUILD)/giralink_roots_test: tests/giralink_roots_test.cpp | $(BUILD)
	$(CXX) $(CXXFLAGS) $(ASAN) -I. $< -o $@

test-giralink-roots: $(BUILD)/giralink_roots_test
	./$(BUILD)/giralink_roots_test

$(BUILD)/giralink_agent_fsm_test: tests/giralink_agent_fsm_test.cpp | $(BUILD)
	$(CXX) $(CXXFLAGS) $(ASAN) -I. $< -o $@

test-giralink-fsm: $(BUILD)/giralink_agent_fsm_test
	./$(BUILD)/giralink_agent_fsm_test

$(BUILD)/giralink_identity_test: tests/giralink_identity_test.cpp | $(BUILD)
	$(CXX) $(CXXFLAGS) $(ASAN) -I. $< -o $@

test-giralink-identity: $(BUILD)/giralink_identity_test
	./$(BUILD)/giralink_identity_test

$(BUILD)/giralink_sealed_test: tests/giralink_sealed_test.cpp | $(BUILD)
	$(CXX) $(CXXFLAGS) $(ASAN) -I. $< -o $@

test-giralink-sealed: $(BUILD)/giralink_sealed_test
	./$(BUILD)/giralink_sealed_test

$(BUILD)/giralink_mailbox_test: tests/giralink_mailbox_test.cpp | $(BUILD)
	$(CXX) $(CXXFLAGS) $(ASAN) -I. $< -o $@

test-giralink-mailbox: $(BUILD)/giralink_mailbox_test
	./$(BUILD)/giralink_mailbox_test

$(BUILD)/giralink_pairing_test: tests/giralink_pairing_test.cpp | $(BUILD)
	$(CXX) $(CXXFLAGS) $(ASAN) -I. $< -o $@

test-giralink-pairing: $(BUILD)/giralink_pairing_test
	./$(BUILD)/giralink_pairing_test

$(BUILD)/giralink_jobs_test: tests/giralink_jobs_test.cpp | $(BUILD)
	$(CXX) $(CXXFLAGS) $(ASAN) -I. $< -o $@

test-giralink-jobs: $(BUILD)/giralink_jobs_test
	./$(BUILD)/giralink_jobs_test

$(BUILD)/giralink_audit_test: tests/giralink_audit_test.cpp arch/host/hal_host.cpp | $(BUILD)
	$(CXX) $(CXXFLAGS) $(ASAN) -I. tests/giralink_audit_test.cpp arch/host/hal_host.cpp -o $@

test-giralink-audit: $(BUILD)/giralink_audit_test
	./$(BUILD)/giralink_audit_test

$(BUILD)/giralink_chunks_test: tests/giralink_chunks_test.cpp | $(BUILD)
	$(CXX) $(CXXFLAGS) $(ASAN) -I. $< -o $@

test-giralink-chunks: $(BUILD)/giralink_chunks_test
	./$(BUILD)/giralink_chunks_test

$(BUILD)/giralink_screenshot_test: tests/giralink_screenshot_test.cpp | $(BUILD)
	$(CXX) $(CXXFLAGS) $(ASAN) -I. $< -o $@

test-giralink-screenshot: $(BUILD)/giralink_screenshot_test
	./$(BUILD)/giralink_screenshot_test

$(BUILD)/giralink_status_test: tests/giralink_status_test.cpp | $(BUILD)
	$(CXX) $(CXXFLAGS) $(ASAN) -I. $< -o $@

test-giralink-status: $(BUILD)/giralink_status_test
	./$(BUILD)/giralink_status_test

$(BUILD)/giralink_ab_test: tests/giralink_ab_test.cpp | $(BUILD)
	$(CXX) $(CXXFLAGS) $(ASAN) -I. $< -o $@

test-giralink-ab: $(BUILD)/giralink_ab_test
	./$(BUILD)/giralink_ab_test

$(BUILD)/giralink_integration_test: tests/giralink_integration_test.cpp | $(BUILD)
	$(CXX) $(CXXFLAGS) $(ASAN) -I. $< -o $@

test-giralink-integration: $(BUILD)/giralink_integration_test
	@if [ -x /home/hatch/.venv-l1/bin/python ]; then PY=/home/hatch/.venv-l1/bin/python; else PY=$${L1_PYTHON:-python3}; fi; \
	$$PY tools/l1_integration_driver.py $(BUILD)/giralink_integration_test

$(BUILD)/giralink_corrections_test: tests/giralink_corrections_test.cpp | $(BUILD)
	$(CXX) $(CXXFLAGS) $(ASAN) -I. $< -o $@

test-giralink-corrections: $(BUILD)/giralink_corrections_test
	./$(BUILD)/giralink_corrections_test

$(BUILD)/giralink_transport_test: tests/giralink_transport_test.cpp arch/host/hal_host.cpp | $(BUILD)
	$(CXX) $(CXXFLAGS) $(ASAN) -I. tests/giralink_transport_test.cpp arch/host/hal_host.cpp -o $@

test-giralink-transport: $(BUILD)/giralink_transport_test
	./$(BUILD)/giralink_transport_test

verify-giralink: test-giralink-roots test-giralink-fsm test-giralink-identity test-giralink-sealed \
	test-giralink-mailbox test-giralink-pairing test-giralink-jobs test-giralink-audit \
	test-giralink-chunks test-giralink-screenshot test-giralink-status test-giralink-ab \
	test-giralink-integration test-giralink-corrections test-giralink-transport
	@echo "=== GiraLink L1 VERIFY-GIRALINK GATE PASSED (0 FAIL) ==="
# === Frente P-RING3-1: gate host verify-ring3-smoke (ANALISE.md §8.1) ===
# Um comando so: `make verify-ring3-smoke`. O binario prova os checks 1-16
# sem QEMU; o alvo encadeia a regressao (check 11). O gate NAO prova a
# entrada real em Ring 3/EL0 no QEMU — so a proxima run do CI prova (§9).
.PHONY: test-ring3-smoke verify-ring3-smoke

$(BUILD)/ring3_smoke_gate: tests/ring3_smoke_gate.cpp | $(BUILD)
	$(CXX) $(CXXFLAGS) $(ASAN) -I. $< -o $@

test-ring3-smoke: $(BUILD)/ring3_smoke_gate
	./$(BUILD)/ring3_smoke_gate

verify-ring3-smoke: test-ring3-smoke verify-fase2 test-fase1-ring3 test-fase1-process test-fase1-e2e
	@echo "=== GiraOS v4.5.0-ring3 VERIFY-RING3-SMOKE GATE PASSED (0 FAIL) ==="

# ---- Wi-Fi/Bluetooth (N3): WPA3-SAE (H2E, P-256), AES-CMAC e os suites de radio/BT/UI.
# Vetores SAE gerados por tests/wpa3_sae_gen.py (Python independente do C++).
$(BUILD)/wpa3_sae_test: tests/wpa3_sae_test.cpp tests/wpa3_sae_vectors.hpp net/wpa3_sae.hpp kernel/crypto/ecc.hpp kernel/crypto/cmac.hpp kernel/crypto/prf_sha256.hpp | $(BUILD)
	$(CXX) $(CXXFLAGS) $(ASAN) -I. $< -o $@

$(BUILD)/wifi_bt_%_tests: tests/wifi_bt_%_tests.hpp tests/fake_ap.hpp | $(BUILD)
	$(CXX) $(CXXFLAGS) $(ASAN) -I. -x c++ $< -o $@

.PHONY: test-wpa3 test-wifi-bt wpa3-vectors-check
test-wpa3: $(BUILD)/wpa3_sae_test
	./$(BUILD)/wpa3_sae_test

# SAE do GiraOS contra o sae.c ORIGINAL do hostap (precisa de rede + libssl-dev; fora do gate padrao).
.PHONY: test-sae-interop
test-sae-interop:
	bash tests/interop/run.sh

# Regenera os vetores e confere que o arquivo versionado esta em dia.
wpa3-vectors-check:
	python3 -I tests/wpa3_sae_gen.py | cmp - tests/wpa3_sae_vectors.hpp && echo "vetores SAE: em dia"

# Enrollee WPS (PIN e PBC): primitivas contra vetores Python e fluxos contra Registrar
# simulado. Nao valida interoperabilidade com AP real (pendente de hardware).
$(BUILD)/wps_test: tests/wps_test.cpp net/wps.hpp kernel/crypto/aes.hpp kernel/crypto/sha2.hpp | $(BUILD)
	$(CXX) $(CXXFLAGS) $(ASAN) -I. $< -o $@

test-wps: $(BUILD)/wps_test
	./$(BUILD)/wps_test

# Carregador de firmware do AR3012 (ath3k) contra aparelho simulado. Hardware real: pendente.
$(BUILD)/ath3k_fw_test: tests/ath3k_fw_test.cpp net/ath3k_fw.hpp | $(BUILD)
	$(CXX) -std=c++20 -O2 -Wall -Wextra -Werror -fno-exceptions -fno-rtti -MMD -MP -fsanitize=address,undefined -fno-sanitize-recover=undefined -I. tests/ath3k_fw_test.cpp -o $@

$(BUILD)/xhci_ar3012_test: tests/xhci_ar3012_test.cpp arch/xhci_ar3012.hpp arch/xhci.hpp arch/btusb.hpp net/ath3k_fw.hpp net/fw_verify.hpp | $(BUILD)
	$(CXX) -std=c++20 -O2 -Wall -Wextra -Werror -fno-exceptions -fno-rtti -MMD -MP -fsanitize=address,undefined -fno-sanitize-recover=undefined -I. tests/xhci_ar3012_test.cpp -o $@

$(BUILD)/qca9565_radio_test: tests/qca9565_radio_test.cpp arch/qca9565/radio.hpp arch/qca9565/phy.hpp arch/qca9565/ini.hpp arch/qca9565/ar9565_initvals.hpp arch/qca9565/eeprom.hpp arch/qca9565/initvals.hpp arch/qca9565/regs.hpp | $(BUILD)
	$(CXX) -std=c++20 -O2 -Wall -Wextra -Werror -fno-exceptions -fno-rtti -MMD -MP -fsanitize=address,undefined -fno-sanitize-recover=undefined -I. tests/qca9565_radio_test.cpp -o $@

# Tabelas reais do AR9565 (ath9k, ISC): o header versionado tem que bater com third_party/ath9k/.
ar9565-initvals-check:
	python3 -I tools/gen_ar9565_initvals.py 2>/dev/null | cmp - arch/qca9565/ar9565_initvals.hpp && echo "initvals AR9565: em dia"

$(BUILD)/bt_native_test: tests/bt_native_test.cpp arch/bt_native.hpp arch/xhci_ar3012.hpp net/bt_ar3012_stack.hpp | $(BUILD)
	$(CXX) -std=c++20 -O2 -Wall -Wextra -Werror -fno-exceptions -fno-rtti -MMD -MP -fsanitize=address,undefined -fno-sanitize-recover=undefined -I. tests/bt_native_test.cpp -o $@

# Cliente do Claude para o GiraOS (nucleo da API + laco do agente), com transporte e ferramentas falsos.
$(BUILD)/claude_api_test: tests/claude_api_test.cpp net/claude_api.hpp | $(BUILD)
	$(CXX) -std=c++20 -O2 -Wall -Wextra -Werror -fno-exceptions -fno-rtti -MMD -MP -fsanitize=address,undefined -fno-sanitize-recover=undefined -I. tests/claude_api_test.cpp -o $@
$(BUILD)/claude_agent_test: tests/claude_agent_test.cpp net/claude_agent.hpp net/claude_api.hpp | $(BUILD)
	$(CXX) -std=c++20 -O2 -Wall -Wextra -Werror -fno-exceptions -fno-rtti -MMD -MP -fsanitize=address,undefined -fno-sanitize-recover=undefined -I. tests/claude_agent_test.cpp -o $@
$(BUILD)/claude_tools_test: tests/claude_tools_test.cpp ui/apps/claude_tools.hpp net/claude_agent.hpp | $(BUILD)
	$(CXX) -std=c++20 -O2 -Wall -Wextra -Werror -fno-exceptions -fno-rtti -MMD -MP -fsanitize=address,undefined -fno-sanitize-recover=undefined -I. tests/claude_tools_test.cpp -o $@
.PHONY: test-claude
test-claude: $(BUILD)/claude_api_test $(BUILD)/claude_agent_test $(BUILD)/claude_tools_test
	./$(BUILD)/claude_tools_test
	./$(BUILD)/claude_api_test
	./$(BUILD)/claude_agent_test

test-dell5558-hw-sim: ar9565-initvals-check $(BUILD)/bt_native_test $(BUILD)/ath3k_fw_test $(BUILD)/xhci_ar3012_test $(BUILD)/qca9565_radio_test
	./$(BUILD)/ath3k_fw_test
	./$(BUILD)/xhci_ar3012_test
	./$(BUILD)/qca9565_radio_test
	./$(BUILD)/bt_native_test

# wifi_bt_dedicated_ui_tests: logica pura das telas dedicadas (ui/net_pages.hpp). Os fluxos de tela
# rodam no simulador: giraos_sim a11y <dir> <w> <h> (secao 8 de tests/a11y_tests.hpp).
test-wifi-bt: $(BUILD)/wifi_bt_radio_tests $(BUILD)/wifi_bt_bt_tests $(BUILD)/wifi_bt_saved_ui_tests $(BUILD)/wifi_bt_dedicated_ui_tests $(BUILD)/wps_test $(BUILD)/ath3k_fw_test
	./$(BUILD)/wifi_bt_radio_tests
	./$(BUILD)/wifi_bt_bt_tests
	./$(BUILD)/wifi_bt_saved_ui_tests
	./$(BUILD)/wifi_bt_dedicated_ui_tests
	./$(BUILD)/wps_test
	./$(BUILD)/ath3k_fw_test

verify-fase1: verify-r3 verify-fase2 test-fase1-pmm-pf test-fase1-vmm test-fase1-process test-fase1-ring3 test-fase1-e2e
	@echo "=== GiraOS v4.5.0-fase1 VERIFY-FASE1 GATE PASSED (0 FAIL) ==="

# v4.7.1: Teste da Caixa-Preta / Flight Recorder automatico + persistencia Windows
test-flight-log: tests/flight_log_test.cpp kernel/flight_log.hpp kernel/flight_persist.hpp kernel/diaglog.hpp ui/ui_trace.hpp
	g++ -std=c++20 -O2 -Wall -Wextra -Werror -fno-exceptions -fno-rtti -fsanitize=address,undefined -I. tests/flight_log_test.cpp -o /tmp/flight_log_test && /tmp/flight_log_test
