#!/usr/bin/env python3
"""GiraOS Elite v2.4 (T-18) — Testes negativos reais para tools/qemu_verify_v22.py.
Valida que boot truncado, kernel panic e timeout/log ausente falham (rc != 0).
"""
import os, subprocess, sys, tempfile

VERIFY = os.path.join(os.path.dirname(__file__), "..", "tools", "qemu_verify_v22.py")

def run_case(name, arch, serial_text, expected_rc):
    with tempfile.TemporaryDirectory() as d:
        if serial_text is not None:
            with open(os.path.join(d, f"{arch}_serial.log"), "w", encoding="utf-8") as f:
                f.write(serial_text)
        r = subprocess.run([sys.executable, VERIFY, arch, d], capture_output=True, text=True)
        if r.returncode != expected_rc:
            print(f"FAIL [{name}]: esperado rc={expected_rc}, obtido rc={r.returncode}\n{r.stdout}\n{r.stderr}")
            sys.exit(1)
        print(f"  OK [{name}]: rc={r.returncode}")

def main():
    # 1. Log ausente (timeout/QEMU nao iniciou) -> rc=2
    run_case("missing_log_timeout", "x86_64", None, 2)
    # 2. Boot truncado antes da sessao iniciar -> rc=1
    run_case("truncated_boot_x86", "x86_64", "GiraOS Elite 2.4\nUEFI Boot OK\n", 1)
    # 3. Kernel panic sem W^X/guardas -> rc=1
    run_case("kernel_panic_arm64", "arm64", "PANIC: excecao dentro do tratador de interrupcao\n", 1)
    # 4. Boot x86_64 completo com marcadores obrigatorios -> rc=0
    good_x86 = (
        "GiraOS Elite 2.4\n"
        "Paginacao: W^X na imagem, pagina 0 ausente, 48 guardas de pilha)\n"
        "Tela: sessao iniciada\n"
    )
    run_case("valid_boot_x86", "x86_64", good_x86, 0)
    print("PASS: T-18 qemu_verify_v22 negative/positive log tests ok (4/4)")

if __name__ == "__main__":
    main()
