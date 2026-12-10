#!/usr/bin/env python3
"""v4.5 a11y — prova do leitor de tela em boot UEFI real no QEMU (Gate N2 da rubrica, eixo 8).

Roteiro so de teclado (sendkey do QEMU, nenhum clique):
  Enter na tela de bloqueio -> Win+Ctrl+Enter liga o Narrador -> F10 abre o Iniciar ->
  digita "configura" + Enter (abre Ajustes) -> Ctrl+F6 leva o foco para dentro da janela ->
  Tab x6 e Shift+Tab x2 percorrem os controles -> Esc -> Win+Ctrl+Enter desliga o Narrador.

Cada fala sai na serial como "[narrador] <nome>, <papel>[, estado]" — o mesmo texto que o
Narrador fala, montado a partir da arvore de acessibilidade (ui/a11y.hpp).

Uso: python3 tests/qemu_a11y_test.py [x86_64|arm64 ...]   (padrao: x86_64 arm64)
"""
import os
import re
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "build", "qemu", "a11y")
os.makedirs(OUT, exist_ok=True)
results = []


def check(name, cond, detail=""):
    results.append(bool(cond))
    print(f"  [{'OK' if cond else 'FALHA'}] {name}" + (f" ({detail})" if detail else ""))


ROLES = ("botão", "interruptor", "guia", "controle deslizante", "campo de texto", "item", "link", "janela", "célula")


def run_arch(arch, timeout_s):
    out = os.path.join(OUT, arch)
    os.makedirs(out, exist_ok=True)
    work = tempfile.mkdtemp(prefix=f"giraa11y_{arch}_")
    script = os.path.join(work, "roteiro.txt")
    steps = [
        "serial Tela: bloqueio",
        "key ret",
        "serial Tela: sessao iniciada",
        "wait 3",
        "key ctrl-meta_l-ret",
        "serial [narrador] Narrador ligado",
        "wait 1",
        "key f10",
        "wait 1",
        "type configura",
        "wait 1",
        "key ret",
        "wait 3",
        "key ctrl-f6",
        "wait 1",
    ]
    for _ in range(6):
        steps += ["key tab", "wait 0.6"]
    steps += ["shot a11y_qemu_%s_foco" % arch]
    for _ in range(2):
        steps += ["key shift-tab", "wait 0.6"]
    steps += ["key esc", "wait 1", "key ctrl-meta_l-ret", "wait 1", "quit"]
    with open(script, "w") as f:
        f.write("\n".join(steps) + "\n")
    cmd = [sys.executable, os.path.join(ROOT, "tools", "qemu_run.py"), arch, out,
           "--script", script, "--timeout", str(timeout_s), "--res", "1280x720"]
    r = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout_s * 4)
    print(r.stdout[-1200:])
    log_path = os.path.join(out, f"{arch}_serial.log")
    log = open(log_path, errors="replace").read().replace("\r", "") if os.path.exists(log_path) else ""
    spoken = [ln.split("[narrador] ", 1)[1].strip() for ln in log.splitlines() if "[narrador] " in ln]
    for s in spoken:
        print("    [serial] [narrador] " + s)
    controls = [s for s in spoken if any((", " + role) in s for role in ROLES)]
    check(f"QEMU {arch}: boot UEFI real ate a sessao grafica", "Tela: sessao iniciada" in log)
    check(f"QEMU {arch}: Win+Ctrl+Enter liga o Narrador (fala na serial)",
          any(s.startswith("Narrador ligado") for s in spoken))
    check(f"QEMU {arch}: so pelo teclado, o foco percorre >= 6 controles nomeados (nome, papel)",
          len(set(controls)) >= 6, f"{len(set(controls))} distintos")
    check(f"QEMU {arch}: nenhum controle lido como 'Controle' sem nome",
          not any(s.startswith("Controle,") for s in controls))
    # Tab ... X(n-2), X(n-1), X(n); Shift+Tab x2 -> X(n-1), X(n-2): volta pelo mesmo caminho
    ok_back = len(controls) >= 8 and controls[-2] == controls[-4] and controls[-1] == controls[-5]
    check(f"QEMU {arch}: Shift+Tab volta pelos mesmos controles (sem armadilha de foco)", ok_back,
          " | ".join(controls[-5:]) if controls else "")
    check(f"QEMU {arch}: Win+Ctrl+Enter desliga o Narrador", "Narrador desligado" in spoken)
    check(f"QEMU {arch}: roteiro concluido", r.returncode == 0, f"rc={r.returncode}")


if __name__ == "__main__":
    archs = sys.argv[1:] or ["x86_64", "arm64"]
    print("=== QEMU a11y v4.5: Narrador lendo da arvore de acessibilidade, so teclado ===")
    for a in archs:
        run_arch(a, 150 if a == "x86_64" else 200)
    fails = results.count(False)
    print(f"{len(results)} verificacoes a11y QEMU, {fails} falhas (saida em {OUT})")
    sys.exit(1 if fails else 0)
