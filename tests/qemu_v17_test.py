#!/usr/bin/env python3
def _gira_read(*a, **kw):
    with open(*a, **kw) as _rf:
        return _rf.read()

"""Testes de hardware emulado no QEMU para a v1.7 do GiraOS Elite:
  * Boot UEFI real x86_64 (OVMF, -cpu max) verificando:
    - `audit`: AES-NI + PCLMULQDQ (hardware) e Intel SHA-NI (hardware);
    - `bench all`: AES-256-GCM [HW==SW OK], SHA-256 [HW==SW OK], ChaCha20-Poly1305 [OK], RAM, KHeap, OmniFS;
    - Pipeline Unix real com `|`, `sort`, `uniq -c`, `head`, `>` e encadeamento `;`.
  * Boot UEFI real ARM64 (AAVMF, -cpu max) verificando:
    - `audit`: ARMv8-AES + PMULL (hardware) e ARMv8-SHA2 (hardware);
    - `bench all`: validacao bit-a-bit ao vivo de ARMv8-AES + PMULL + ARMv8-SHA2 contra software CT;
    - Pipeline Unix real em AArch64.

Uso: python3 tests/qemu_v17_test.py [pasta_saida]
"""
import os
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, "build", "qemu", "v17")
os.makedirs(OUT, exist_ok=True)

results = []


def check(name, cond, detail=""):
    results.append(bool(cond))
    print(f"  [{'OK' if cond else 'FALHA'}] {name}" + (f" ({detail})" if detail else ""))


def run_arch(arch, expected_aes, expected_sha, timeout_s):
    out = os.path.join(OUT, arch)
    os.makedirs(out, exist_ok=True)
    work = tempfile.mkdtemp(prefix=f"girav17_{arch}_")
    script = os.path.join(work, "roteiro.txt")
    with open(script, "w") as f:
        f.write("\n".join([
            "serial Tela: bloqueio",
            "key ret",
            "serial Tela: sessao iniciada",
            "wait 2",
            "key f4",
            "wait 2",
            "send audit",
            "wait 2",
            "send bench all",
            # Esperar o fim do bench pela ultima linha dele ("OmniFS VFS",
            # kernel/bench.hpp: run_vfs e a ultima suite de run()) em vez
            # de um `wait` fixo: o bench no TCG pode levar mais que 4 s e o
            # `quit` do roteiro cortaria o pipeline antes de ele rodar.
            "serial OmniFS VFS",
            "send mkdir /tmp",
            "wait 1",
            "send echo zeta\\nalfa\\nbeta\\nalfa > /tmp/in.txt ; cat /tmp/in.txt | sort | uniq -c | head 2 > /tmp/out.txt ; cat /tmp/out.txt",
            "wait 2",
            f"shot v17_qemu_{arch}_bench",
            "quit",
        ]) + "\n")
    cmd = [
        sys.executable, os.path.join(ROOT, "tools", "qemu_run.py"),
        arch, out,
        "--script", script,
        "--timeout", str(timeout_s),
        "--res", "1280x800",
    ]
    # Timeout do harness = guarda interno do qemu_run.py (timeout*4): o
    # harness nunca pode matar a run antes do roteiro. Antes, no ARM64
    # (timeout_s=180), o harness vencia aos 360 s mas o pior caso do
    # roteiro e 2 esperas `serial` de 180 s + ~11 s de waits = ~371 s.
    r = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout_s * 4)
    print(r.stdout[-1500:])
    log_path = os.path.join(out, f"{arch}_serial.log")
    log = _gira_read(log_path, errors="replace").replace("\r", "") if os.path.exists(log_path) else ""

    check(f"QEMU {arch} v1.7: boot UEFI real ate sessao grafica", "Tela: sessao iniciada" in log)
    check(f"QEMU {arch} v1.7: `audit` ativa {expected_aes}", expected_aes in log)
    check(f"QEMU {arch} v1.7: `audit` ativa {expected_sha}", expected_sha in log)
    hw_ok_count = log.count("[HW==SW OK]")
    check(f"QEMU {arch} v1.7: `bench all` valida AES-GCM e SHA-256 bit-a-bit (HW==SW OK x2)",
          hw_ok_count >= 2 and "ChaCha20-Poly1305" in log and "RFC 8439 [OK]" in log and "OmniFS VFS" in log,
          f"hw_ok={hw_ok_count}")
    check(f"QEMU {arch} v1.7: pipeline Unix (sort | uniq -c | head 2 > arq) produz '2 alfa' e '1 beta'",
          "2 alfa" in log and "1 beta" in log)
    check(f"QEMU {arch} v1.7: concluiu roteiro com sucesso", r.returncode == 0, f"rc={r.returncode}")


if __name__ == "__main__":
    print("=== QEMU v1.7: x86_64 (AES-NI+PCLMULQDQ+SHA-NI) & ARM64 (ARMv8-AES+PMULL+SHA2) ===")
    run_arch("x86_64", "AES-NI + PCLMULQDQ (hardware)", "Intel SHA-NI (hardware)", 150)
    run_arch("arm64", "ARMv8-AES + PMULL (hardware)", "ARMv8-SHA2 (hardware)", 180)
    fails = results.count(False)
    print(f"{len(results)} verificacoes v1.7 QEMU, {fails} falhas (saida em {OUT})")
    sys.exit(1 if fails else 0)

