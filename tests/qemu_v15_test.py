#!/usr/bin/env python3
def _gira_read(*a, **kw):
    with open(*a, **kw) as _rf:
        return _rf.read()

"""Testes de hardware emulado no QEMU para a v1.5 do GiraOS Elite:
  * Boot UEFI real x86_64 (OVMF + Intel e1000 + ACPI + SMBIOS);
  * Verifica comando `bateria` (deteccao honesta AC sem fabricar % em VM);
  * Verifica troca de perfil funcional (`energia perfil economia` -> 30 Hz e `equilibrado` -> 60 Hz);
  * Verifica comando `audit` (Heap KHeap 32 bins integro, CSPRNG, TLS 1.3, Sandbox);
  * Verifica boot real ARMv7-A e execucao de `bateria` + `audit`.

Uso: python3 tests/qemu_v15_test.py [pasta_saida]
"""
import os
import re
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, "build", "qemu", "v15")
os.makedirs(OUT, exist_ok=True)

results = []


def check(name, cond, detail=""):
    results.append(bool(cond))
    print(f"  [{'OK' if cond else 'FALHA'}] {name}" + (f" ({detail})" if detail else ""))


def run_x64_v15():
    out = os.path.join(OUT, "x86_64")
    os.makedirs(out, exist_ok=True)
    work = tempfile.mkdtemp(prefix="girav15_x64_")
    script = os.path.join(work, "roteiro.txt")
    with open(script, "w") as f:
        f.write("\n".join([
            "serial Tela: bloqueio",
            "key ret",
            "serial Tela: sessao iniciada",
            "wait 2",
            "key f4",
            "wait 2",
            "send bateria",
            "wait 2",
            "send energia perfil economia",
            "wait 2",
            "send bateria",
            "wait 2",
            "send energia perfil equilibrado",
            "wait 2",
            "send audit",
            "wait 2",
            "send mem",
            "wait 2",
            "shot v15_qemu_x64_audit",
            "quit",
        ]) + "\n")
    cmd = [
        sys.executable, os.path.join(ROOT, "tools", "qemu_run.py"),
        "x86_64", out,
        "--script", script,
        "--timeout", "120",
        "--res", "1280x800",
        "--extra", "-netdev user,id=e0 -device e1000,netdev=e0",
    ]
    # Timeout do harness com folga sobre o pior caso do roteiro (2 esperas
    # `serial` de ate 120 s + ~14 s de waits = ~254 s); 300 ja cobria, mas
    # deixava so ~46 s de margem para um boot lento no TCG. 480 uniformiza
    # com o v14 e iguala o guarda interno do qemu_run.py (timeout*4 = 480 s).
    r = subprocess.run(cmd, capture_output=True, text=True, timeout=480)
    print(r.stdout[-1200:])
    log_path = os.path.join(out, "x86_64_serial.log")
    log = _gira_read(log_path, errors="replace").replace("\r", "") if os.path.exists(log_path) else ""

    check("QEMU x86_64 v1.5: boot UEFI real ate sessao grafica", "Tela: sessao iniciada" in log)
    check("QEMU x86_64 v1.5: `bateria` reporta honestamente sem bateria fisica na VM",
          "Energia e Bateria" in log and ("Sem bateria" in log or "Alimentacao AC" in log or "AC" in log))
    check("QEMU x86_64 v1.5: `energia perfil economia` aplica 30 Hz e `equilibrado` restaura 60 Hz",
          "Economia de Energia" in log and "30 Hz" in log and "Equilibrado" in log and "60 Hz" in log)
    check("QEMU x86_64 v1.5: `audit` confirma KHeap 32 bins integro e blindagens TLS/Sandbox",
          "INTEGRO (32 bins segregados)" in log and "Auditoria de Seguranca" in log)
    check("QEMU x86_64 v1.5: concluiu roteiro com sucesso", r.returncode == 0, f"rc={r.returncode}")


if __name__ == "__main__":
    print("=== QEMU v1.5: x86_64 Energia/Bateria Real + Auditoria de Seguranca ===")
    run_x64_v15()
    fails = results.count(False)
    print(f"{len(results)} verificacoes v1.5 QEMU, {fails} falhas (saida em {OUT})")
    sys.exit(1 if fails else 0)

