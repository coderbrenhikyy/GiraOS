#!/usr/bin/env python3
def _gira_read(*a, **kw):
    with open(*a, **kw) as _rf:
        return _rf.read()

"""Testes de hardware emulado no QEMU para a v1.4 do GiraOS Elite:
  1. x86_64 com placa Intel e1000 real (-device e1000,netdev=e0, sem virtio-net):
       * driver nativo arch/e1000.hpp detecta PCI 8086:100E, le MAC e sobe enlace;
       * DHCP entrega 10.0.2.15/24 + pilha IPv6 configura link-local fe80::;
       * inventario real de hardware (comando `drivers`);
       * download automatico de manifesto .gdrv e pacote de driver por HTTP real
         (10.0.2.2:<porta>), verificacao SHA-256, instalacao em /disco/drivers/
         e aplicacao de otimizacao no nucleo;
       * captura de telas reais no QEMU (area de trabalho, pílula com pesquisa,
         Configuracoes -> Dispositivos e Drivers, terminal).
  2. ARMv7-A (32 bits UEFI: build/armv7/EFI/BOOT/BOOTARM.EFI) no qemu-system-arm
     com AAVMF32_CODE.fd: boot real, interface grafica e shell.

Uso: python3 tests/qemu_v14_test.py [pasta_saida]
"""
import hashlib
import http.server
import os
import re
import socketserver
import subprocess
import sys
import tempfile
import threading

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, "build", "qemu", "v14")
os.makedirs(OUT, exist_ok=True)

PKG_PAYLOAD = b"GDRV1\nprefetch=320\nrep_min=64\nprofile=QEMU x86_64 e1000 Otimizado\n"
PKG_SHA = hashlib.sha256(PKG_PAYLOAD).hexdigest()


def start_driver_server():
    class Handler(http.server.BaseHTTPRequestHandler):
        def log_message(self, fmt, *args):
            pass

        def do_GET(self):
            port = self.server.server_address[1]
            if self.path == "/manifest.gdrv":
                body = (
                    f"pkg|x64-e1000-opt|pci:8086:100e|x86_64|Intel e1000 + Perfil x64|1.4|"
                    f"http://10.0.2.2:{port}/x64_e1000.gdrv|{PKG_SHA}|prefetch=320\n"
                    f"pkg|ausente-hw|pci:9999:9999|x86_64|Dispositivo Ausente|1.0|"
                    f"http://10.0.2.2:{port}/none.gdrv|{PKG_SHA}|\n"
                ).encode()
                self.send_response(200)
                self.send_header("Content-Type", "text/plain")
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)
            elif self.path == "/x64_e1000.gdrv":
                self.send_response(200)
                self.send_header("Content-Type", "application/octet-stream")
                self.send_header("Content-Length", str(len(PKG_PAYLOAD)))
                self.end_headers()
                self.wfile.write(PKG_PAYLOAD)
            else:
                self.send_response(404)
                self.end_headers()

    httpd = socketserver.TCPServer(("127.0.0.1", 0), Handler)
    port = httpd.server_address[1]
    th = threading.Thread(target=httpd.serve_forever, daemon=True)
    th.start()
    return httpd, port


results = []


def check(name, cond, detail=""):
    results.append(bool(cond))
    print(f"  [{'OK' if cond else 'FALHA'}] {name}" + (f" ({detail})" if detail else ""))


def run_x64_e1000_and_drivers():
    out = os.path.join(OUT, "x86_64_e1000")
    os.makedirs(out, exist_ok=True)
    httpd, port = start_driver_server()
    try:
        work = tempfile.mkdtemp(prefix="girav14_")
        script = os.path.join(work, "roteiro.txt")
        with open(script, "w") as f:
            f.write("\n".join([
                "serial Rede: IPv4",
                "serial Tela: bloqueio",
                "shot v14_qemu_bloqueio",
                "key ret",
                "serial Tela: sessao iniciada",
                "wait 2",
                "shot v14_qemu_area_trabalho",
                "key f4",
                "wait 2",
                "send rede",
                "wait 3",
                "send drivers",
                "wait 2",
                f"send drivers repo http://10.0.2.2:{port}",
                "wait 2",
                "send drivers atualizar",
                "wait 10",
                "send drivers",
                "wait 2",
                "send ls /disco/drivers",
                "wait 2",
                "send mem",
                "wait 2",
                "shot v14_qemu_e1000_drivers",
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
        # Timeout do harness >= pior caso do roteiro: 3 esperas `serial` de
        # ate 120 s cada (Rede: IPv4, bloqueio, sessao) + ~25 s de waits =
        # ~385 s. Com 300 o harness matava a run antes do roteiro terminar.
        r = subprocess.run(cmd, capture_output=True, text=True, timeout=480)
        print(r.stdout[-1200:])
        # [P-RING3-1 Passo 5] Guarda de existencia do log (mesmo padrao do
        # v15/v17): se o QEMU morrer antes de criar o log, o teste reporta
        # FALHA limpa em vez de morrer com FileNotFoundError.
        log_path = os.path.join(out, "x86_64_serial.log")
        log = _gira_read(log_path, errors="replace").replace("\r", "") if os.path.exists(log_path) else ""
    finally:
        httpd.shutdown()
        httpd.server_close()

    check("x86_64 e1000: driver nativo Intel e1000 detecta PCI 8086:100E",
          re.search(r"Rede: Intel e1000", log) is not None)
    check("x86_64 e1000: DHCP entrega IPv4 10.0.2.15/24 sobre e1000",
          re.search(r"Rede: IPv4 10\.0\.2\.15/24 gateway 10\.0\.2\.2", log) is not None)
    check("x86_64 e1000: comando rede exibe IPv6 link-local (fe80::)",
          re.search(r"IPv6\s+fe80::", log) is not None)
    check("x86_64 e1000: deteccao automatica de hardware e inventario (`drivers`)",
          re.search(r"Categoria\s+\S+", log) is not None and "pci:8086:100e" in log)
    check("x86_64 e1000: download HTTP real + verificacao SHA-256 + instalacao de driver .gdrv",
          "x64-e1000-opt" in log and "[INSTALADO]" in log and "x64-e1000-opt.gdrv" in log)
    check("x86_64 e1000: QEMU chegou ao fim do roteiro", r.returncode == 0, f"rc={r.returncode}")


def run_armv7_boot():
    efi = os.path.join(ROOT, "build", "armv7", "EFI", "BOOT", "BOOTARM.EFI")
    if not os.path.exists(efi):
        check("ARMv7: BOOTARM.EFI presente", False, "ausente")
        return
    out = os.path.join(OUT, "armv7")
    os.makedirs(out, exist_ok=True)
    work = tempfile.mkdtemp(prefix="girav14_arm32_")
    script = os.path.join(work, "roteiro.txt")
    with open(script, "w") as f:
        f.write("\n".join([
            "serial Tela: bloqueio",
            "shot v14_qemu_armv7_bloqueio",
            "key ret",
            "serial Tela: sessao iniciada",
            "wait 2",
            "key f4",
            "wait 2",
            "send sys",
            "wait 3",
            "send drivers",
            "wait 2",
            "send mem",
            "wait 2",
            "shot v14_qemu_armv7_desktop",
            "quit",
        ]) + "\n")
    cmd = [
        sys.executable, os.path.join(ROOT, "tools", "qemu_run.py"),
        "armv7", out,
        "--script", script,
        "--timeout", "120",
        "--res", "1024x768",
        "--cfg", "modo=firmware;teclado=us",
    ]
    # Uniformiza com o x86_64 (480): o pior caso aqui e ~251 s (2 esperas
    # `serial` de 120 s + waits) e ja cabia em 300, mas 480 da margem para
    # um boot lento no TCG e iguala o guarda interno do qemu_run.py (480 s).
    r = subprocess.run(cmd, capture_output=True, text=True, timeout=480)
    print(r.stdout[-1200:])
    log_path = os.path.join(out, "armv7_serial.log")
    log = _gira_read(log_path, errors="replace").replace("\r", "") if os.path.exists(log_path) else ""
    check("ARMv7: boot real no qemu-system-arm com AAVMF32 ate a tela de bloqueio",
          "Tela: bloqueio" in log and "ARMv7-A" in log)
    check("ARMv7: sessao grafica iniciada e comandos sys/drivers/mem respondem",
          "Tela: sessao iniciada" in log and "Heap kernel" in log)
    check("ARMv7: QEMU chegou ao fim do roteiro", r.returncode == 0, f"rc={r.returncode}")


if __name__ == "__main__":
    print("=== QEMU v1.4: x86_64 Intel e1000 + IPv6 + Auto-Drivers HTTP/SHA-256 ===")
    run_x64_e1000_and_drivers()
    print("=== QEMU v1.4: ARMv7-A (32 bits UEFI) boot real ===")
    run_armv7_boot()
    fails = results.count(False)
    print(f"{len(results)} verificacoes v1.4 QEMU, {fails} falhas (saida em {OUT})")
    sys.exit(1 if fails else 0)

