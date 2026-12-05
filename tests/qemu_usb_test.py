#!/usr/bin/env python3
"""Teste do USB nativo v1.3 (arch/xhci.hpp) no QEMU com firmware UEFI real.

Seis rodadas:

  1. x86_64 q35, so USB (qemu-xhci + usb-kbd + usb-tablet), sem giraos.cfg:
     a escolha automatica vai para o modo nativo (maquina virtual, HID USB em
     porta raiz de xHCI); o teclado USB digita um comando (com Shift e
     simbolos) e o tablet entrega a posicao absoluta exata.
  2. x86_64 pc (i440FX) com UHCI (-usb): nao e xHCI, entao a entrada fica
     com o firmware (modo firmware, motivo 9).
  3. x86_64 q35 com um hub USB na porta raiz e o teclado atras dele (porta 1.1),
     mais o tablet na porta raiz 2: o driver nativo enumera o hub e o teclado.
  3b. dois hubs em cascata (teclado em 1.1.1): o driver nativo chega ao terceiro nivel.
  4. ARM64 virt, modo nativo forcado e sem virtio-input: teclado e mouse
     relativo so pelo xHCI nativo.
  5. x86_64 pc (i440FX) com CPU qemu64 (sem paginas de 1 GiB) e xHCI: o OVMF
     poe o BAR de 64 bits do xHCI em 768 GiB, acima da faixa principal das
     tabelas de pagina (512 GiB). Antes da correcao a thread de entrada caia em
     #PF (panico) no primeiro acesso; agora o BAR e mapeado a parte.

Uso: tests/qemu_usb_test.py [pasta_saida]
Saida: N verificacoes, M falhas.
"""
import os, re, subprocess, sys, tempfile

root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
out = sys.argv[1] if len(sys.argv) > 1 else os.path.join(root, "build", "qemu", "usb")
os.makedirs(out, exist_ok=True)
results = []


def check(name, ok, detail=""):
    results.append(ok)
    print("  [%s] %s%s" % ("OK" if ok else "FALHA", name, (": " + detail) if detail else ""))


def run(name, arch, script, devices=None, cfg=None, extra=None, timeout=120, wait_for="Nucleo:"):
    d = os.path.join(out, name)
    os.makedirs(d, exist_ok=True)
    fd, path = tempfile.mkstemp(prefix="roteiro_", suffix=".txt")
    with os.fdopen(fd, "w") as f:
        f.write("\n".join(["serial " + wait_for, "serial Tela: bloqueio", "key ret", "serial Tela: sessao iniciada", "wait 1", "key f4", "wait 2"] + script + ["quit"]) + "\n")
    cmd = [sys.executable, os.path.join(root, "tools", "qemu_run.py"), arch, d, "--script", path, "--timeout", str(timeout)]
    if devices is not None:
        cmd += ["--dispositivos", devices]
    if cfg:
        cmd += ["--cfg", cfg]
    cmd += extra or []
    r = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout * 6)
    os.remove(path)
    log = open(os.path.join(d, arch + "_serial.log"), errors="replace").read().replace("\r", "")
    log = re.sub(r"\x1b\[[0-9;]*[A-Za-z]", "", log)
    print("== %s (%s): QEMU codigo %d" % (name, arch, r.returncode))
    return r, log


VGA = "-vga none -device bochs-display,xres=1280,yres=800"

# ------------------------------------------------------------------ 1. so USB, escolha automatica
r, log = run("x86_usb_auto", "x86_64", [
    "type echo", "key spc", "key shift-t", "type este-1/2_ok", "key ret", "wait 2",
    "toque 0.25 0.75", "wait 1",
    "type usb", "key ret", "wait 2",
    "shot usb_auto",
], devices=VGA + " -device qemu-xhci -device usb-kbd -device usb-tablet", cfg="teclado=us")
check("modo automatico nativo em VM com HID USB so em xHCI",
      "Modo: nativo (maquina virtual com HID USB em xHCI: driver xHCI nativo)" in log)
check("xHCI nativo enumera teclado e tablet", "xHCI nativo: 8 portas, 2 dispositivos, 1 teclado, 1 tablet" in log)
check("nucleo preemptivo ativo (o modo nativo trouxe SMP)", re.search(r"Nucleo: preemptiva, x2?APIC", log) is not None)
check("teclado USB digita com Shift e simbolos (relatorio boot -> scancode -> layout US)",
      re.search(r"^Teste-1/2_ok\s*$", log, re.M) is not None)
m = re.search(r"relatorios: teclado (\d+), ponteiro (\d+), outros \d+, ultima posicao absoluta (\d+),(\d+)", log)
check("tablet USB entrega a posicao absoluta (0,25; 0,75 -> 16384, 49150)",
      m is not None and abs(int(m.group(3)) - 16384) <= 2 and abs(int(m.group(4)) - 49150) <= 2,
      m.group(0) if m else "sem relatorio")
check("QEMU chegou ao fim do roteiro (x86 so USB)", r.returncode == 0)

# ------------------------------------------------------------------ 2. UHCI: fica com o firmware
r, log = run("x86_uhci", "x86_64", ["send usb", "wait 2"],
             devices=VGA + " -usb -device usb-kbd -device usb-tablet", extra=["--machine", "pc"], wait_for="Entrada:")
check("UHCI (nao xHCI): entrada pelo firmware",
      "Modo: firmware UEFI (teclado/mouse/toque USB sem virtio: entrada pelo firmware)" in log)
check("QEMU chegou ao fim do roteiro (UHCI)", r.returncode == 0)

# ------------------------------------------------------------------ 3. teclado atras de hub: nativo
# Hub na porta raiz 1, teclado na porta 1.1 e tablet direto na porta raiz 2: os tres sao
# enumerados pelo driver nativo, e o teclado digita pelo hub.
r, log = run("x86_hub", "x86_64", [
    "type echo", "key spc", "type hub-ok", "key ret", "wait 2",
    "toque 0.25 0.75", "wait 1",
    "type usb", "key ret", "wait 2",
], devices=VGA + " -device qemu-xhci,id=xh -device usb-hub,bus=xh.0,port=1"
               " -device usb-kbd,bus=xh.0,port=1.1 -device usb-tablet,bus=xh.0,port=2", cfg="teclado=us")
check("hub USB em VM: modo automatico nativo",
      "Modo: nativo (maquina virtual com HID USB em xHCI: driver xHCI nativo)" in log)
check("xHCI nativo enumera hub, teclado atras dele e tablet",
      "xHCI nativo: 8 portas, 3 dispositivos, 1 hub, 1 teclado, 1 tablet" in log)
check("teclado atras de hub digita pelo driver nativo", re.search(r"^hub-ok\s*$", log, re.M) is not None)
m = re.search(r"relatorios: teclado (\d+), ponteiro (\d+), outros \d+, ultima posicao absoluta (\d+),(\d+)", log)
check("tablet na porta raiz 2 continua entregando a posicao absoluta",
      m is not None and abs(int(m.group(3)) - 16384) <= 2 and abs(int(m.group(4)) - 49150) <= 2,
      m.group(0) if m else "sem relatorio")
check("QEMU chegou ao fim do roteiro (hub)", r.returncode == 0)

# ------------------------------------------------------------------ 3b. hub atras de hub: nativo
r, log = run("x86_hub2", "x86_64", [
    "type echo", "key spc", "type dois-hubs", "key ret", "wait 2",
], devices=VGA + " -device qemu-xhci,id=xh -device usb-hub,bus=xh.0,port=1"
               " -device usb-hub,bus=xh.0,port=1.1 -device usb-kbd,bus=xh.0,port=1.1.1", cfg="teclado=us")
check("dois niveis de hub: teclado no terceiro nivel digita",
      re.search(r"^dois-hubs\s*$", log, re.M) is not None)
check("dois niveis de hub: driver conta os dois hubs",
      "xHCI nativo: 8 portas, 3 dispositivos, 2 hubs, 1 teclado" in log, re.search(r"xHCI nativo: [^\n]*", log).group(0) if re.search(r"xHCI nativo: [^\n]*", log) else "sem linha")
check("QEMU chegou ao fim do roteiro (dois hubs)", r.returncode == 0)

# ------------------------------------------------------------------ 4. ARM64 nativo so USB
r, log = run("arm64_usb", "arm64", [
    "type echo", "key spc", "type arm", "key shift-u", "type sb", "key ret", "wait 2",
    "mouse 40 30", "wait 1", "mouse -20 10", "wait 1",
    "send usb", "wait 3",
    "shot usb_arm64",
], cfg="modo=nativo;teclado=us", extra=["--no-virtio"], timeout=150, wait_for="Entrada:")
check("ARM64: xHCI nativo enumera teclado e mouse", "xHCI nativo: 8 portas, 2 dispositivos, 1 teclado, 1 mouse" in log)
check("ARM64: teclado USB digita (com Shift)", re.search(r"^armUsb\s*$", log, re.M) is not None)
m = re.search(r"relatorios: teclado (\d+), ponteiro (\d+)", log)
check("ARM64: mouse USB relativo entrega relatorios", m is not None and int(m.group(2)) >= 2, m.group(0) if m else "sem relatorio")
check("QEMU chegou ao fim do roteiro (ARM64)", r.returncode == 0)

# ------------------------------------------------------------------ 5. i440FX + qemu64: BAR acima de 512 GiB
r, log = run("x86_bar_alto", "x86_64", [
    "type echo", "key spc", "type bar-alto", "key ret", "wait 2",
    "toque 0.5 0.25", "wait 1",
    "type cpus", "key ret", "wait 2",
    "type usb", "key ret", "wait 2",
    "shot bar_alto",
], devices=VGA + " -device qemu-xhci -device usb-kbd -device usb-tablet", cfg="teclado=us",
   extra=["--machine", "pc", "--cpu", "qemu64"])
m = re.search(r"paginacao propria \(2 MiB, 512 GiB \+ (\d+) GiB de BARs PCI acima", log)
check("CPU sem paginas de 1 GiB: o BAR do xHCI acima de 512 GiB ganha mapa proprio",
      m is not None, m.group(0) if m else "sem a linha do nucleo com o mapa extra")
check("sem panico na thread de entrada", "PANICO" not in log)
check("teclado USB digita com o BAR alto", re.search(r"^bar-alto\s*$", log, re.M) is not None)
m = re.search(r"relatorios: teclado (\d+), ponteiro (\d+), outros \d+, ultima posicao absoluta (\d+),(\d+)", log)
check("tablet USB entrega a posicao (0,5; 0,25 -> 32767, 16384)",
      m is not None and abs(int(m.group(3)) - 32767) <= 2 and abs(int(m.group(4)) - 16384) <= 2,
      m.group(0) if m else "sem relatorio")
check("cpus mostra a linha do nucleo inteira", re.search(r"^Nucleo\s+preemptiva.*guardas de pilha\)\s*$", log, re.M) is not None)
check("QEMU chegou ao fim do roteiro (BAR alto)", r.returncode == 0)

fails = results.count(False)
print("%d verificacoes, %d falhas (capturas e serial em %s)" % (len(results), fails, out))
sys.exit(1 if fails else 0)
