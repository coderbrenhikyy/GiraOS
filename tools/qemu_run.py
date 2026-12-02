#!/usr/bin/env python3
"""GiraOS Elite — executor de boot real no QEMU (x86_64 / ARM64 / ARMv7).

Monta um volume FAT virtual (vvfat) com EFI/BOOT/BOOT*.EFI e, opcionalmente,
a pasta giraos_disk/, liga o QEMU com o firmware UEFI (OVMF/AAVMF), injeta
teclas e movimentos de mouse pelo monitor HMP e grava capturas de tela PNG.

Uso:
  tools/qemu_run.py <arch> <saida_dir> [--disk DIR] [--script ARQ] [--res WxH]
                    [--timeout S] [--extra "args qemu"]

O roteiro (--script) tem um comando por linha:
  wait <segundos>        aguarda
  key <tecla>            ex.: ret, f2, ctrl-w, a, shift-a, esc, spc
  type <texto>           digita ASCII (letras, numeros, espaco e . / - _)
  mouse <dx> <dy>        movimento relativo
  click [left|right]     clique
  shot <nome>            captura <saida_dir>/<nome>.png
  serial <texto>         espera <texto> aparecer na serial (ate o timeout)
  send <texto>           digita <texto> + Enter pela porta serial (COM1/PL011):
                         independe do layout de teclado (ABNT2/US)
  quit                   encerra

Rede (--net): placa virtio-net-pci na rede "user" do QEMU (DHCP 10.0.2.15,
gateway 10.0.2.2, DNS 10.0.2.3). Conexoes TCP para 10.0.2.2:<porta> chegam
ao 127.0.0.1:<porta> do hospedeiro.
"""
import os, sys, socket, subprocess, time, shutil, argparse, tempfile

FW = {
    "x86_64": ("/usr/share/OVMF/OVMF_CODE_4M.fd", "/usr/share/OVMF/OVMF_VARS_4M.fd", "BOOTX64.EFI"),
    "arm64":  ("/usr/share/AAVMF/AAVMF_CODE.no-secboot.fd", "/usr/share/AAVMF/AAVMF_VARS.fd", "BOOTAA64.EFI"),
    "armv7":  ("/usr/share/AAVMF/AAVMF32_CODE.fd", "/usr/share/AAVMF/AAVMF32_VARS.fd", "BOOTARM.EFI"),
}

KEYMAP = {" ": "spc", ".": "dot", "/": "slash", "-": "minus", "_": "shift-minus",
          ",": "comma", "=": "equal", ";": "semicolon", ":": "shift-semicolon", "\n": "ret"}


class Hmp:
    def __init__(self, path):
        self.s = None
        for _ in range(200):
            try:
                s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
                s.connect(path)
                self.s = s
                break
            except OSError:
                time.sleep(0.05)
        if not self.s:
            raise RuntimeError("monitor QEMU indisponivel")
        self.s.settimeout(5)
        self._read_prompt()

    def _read_prompt(self):
        buf = b""
        end = time.time() + 5
        while b"(qemu)" not in buf and time.time() < end:
            try:
                buf += self.s.recv(4096)
            except socket.timeout:
                break
        return buf

    def cmd(self, c):
        self.s.sendall((c + "\n").encode())
        return self._read_prompt()


def ppm_to_png(ppm, png):
    try:
        from PIL import Image
        Image.open(ppm).save(png)
        os.remove(ppm)
    except Exception as e:  # pragma: no cover
        print("aviso: conversao PNG falhou:", e)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("arch", choices=FW.keys())
    ap.add_argument("out")
    ap.add_argument("--disk")
    ap.add_argument("--script")
    ap.add_argument("--res", default="1280x800")
    ap.add_argument("--timeout", type=float, default=60)
    ap.add_argument("--mem", default="1024")
    ap.add_argument("--extra", default="")
    ap.add_argument("--efi", help="caminho do .EFI (padrao: build/<arch>/EFI/BOOT/...)")
    ap.add_argument("--cfg", help="conteudo de giraos.cfg (ex.: 'modo=firmware')")
    ap.add_argument("--no-virtio", action="store_true", help="sem virtio-input (so USB)")
    ap.add_argument("--net", action="store_true", help="virtio-net na rede 'user' do QEMU")
    a = ap.parse_args()

    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    code, vars_tpl, efi_name = FW[a.arch]
    efi = a.efi or os.path.join(root, "build", a.arch, "EFI", "BOOT", efi_name)
    if not os.path.exists(efi):
        sys.exit("EFI ausente: " + efi)
    os.makedirs(a.out, exist_ok=True)
    work = tempfile.mkdtemp(prefix="giraqemu_")
    esp = os.path.join(work, "esp")
    os.makedirs(os.path.join(esp, "EFI", "BOOT"))
    shutil.copy(efi, os.path.join(esp, "EFI", "BOOT", efi_name))
    if a.disk:
        shutil.copytree(a.disk, os.path.join(esp, "giraos_disk"))
    if a.cfg:
        with open(os.path.join(esp, "giraos.cfg"), "w") as f:
            f.write(a.cfg.replace(";", "\n") + "\n")
    vars_copy = os.path.join(work, "vars.fd")
    shutil.copy(vars_tpl, vars_copy)
    mon = os.path.join(work, "mon.sock")
    serial = os.path.join(a.out, a.arch + "_serial.log")
    w, h = a.res.split("x")

    if a.arch == "x86_64":
        cmd = ["qemu-system-x86_64", "-machine", "q35", "-cpu", "max", "-smp", "2",
               "-vga", "none", "-device", "bochs-display,xres=%s,yres=%s" % (w, h)]
    elif a.arch == "arm64":
        cmd = ["qemu-system-aarch64", "-machine", "virt", "-cpu", "max", "-smp", "2", "-device", "ramfb"]
        if not a.no_virtio:
            cmd += ["-device", "virtio-keyboard-pci", "-device", "virtio-tablet-pci"]
        cmd += ["-device", "qemu-xhci", "-device", "usb-kbd", "-device", "usb-mouse"]
    else:
        cmd = ["qemu-system-arm", "-machine", "virt", "-cpu", "cortex-a15", "-smp", "1", "-device", "ramfb"]
        if not a.no_virtio:
            cmd += ["-device", "virtio-keyboard-pci", "-device", "virtio-tablet-pci"]
        cmd += ["-device", "qemu-xhci", "-device", "usb-kbd", "-device", "usb-mouse"]
    pflash_code = os.path.join(work, "code.fd")
    shutil.copy(code, pflash_code)
    if a.arch != "x86_64":
        # AAVMF exige pflash de 64 MiB
        for p in (pflash_code, vars_copy):
            with open(p, "r+b") as f:
                f.seek(0, 2)
                if f.tell() < 64 << 20:
                    f.truncate(64 << 20)
    cmd += ["-m", a.mem,
            "-drive", "if=pflash,format=raw,unit=0,readonly=on,file=" + pflash_code,
            "-drive", "if=pflash,format=raw,unit=1,file=" + vars_copy,
            "-drive", "format=raw,file=fat:rw:" + esp,
            "-display", "none", "-monitor", "unix:%s,server,nowait" % mon]
    ser_sock = os.path.join(work, "ser.sock")
    cmd += ["-chardev", "socket,id=ser0,path=%s,server=on,wait=off,logfile=%s" % (ser_sock, serial), "-serial", "chardev:ser0"]
    if a.net:
        cmd += ["-netdev", "user,id=n0", "-device", "virtio-net-pci,netdev=n0"]
    else:
        cmd += ["-net", "none"]
    cmd += ["-no-reboot"]
    if a.extra:
        import shlex
        cmd += shlex.split(a.extra)
    print("[qemu]", " ".join(cmd))
    proc = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    rc = 0
    try:
        hmp = Hmp(mon)
        ser = None
        for _ in range(100):
            try:
                ser = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
                ser.connect(ser_sock)
                break
            except OSError:
                ser = None
                time.sleep(0.05)
        if ser:
            # O QEMU para de emitir (e de gravar o logfile) se o cliente do socket
            # nao le: uma thread esvazia o socket; o texto fica no logfile.
            import threading
            def drain(sock):
                try:
                    while sock.recv(65536):
                        pass
                except OSError:
                    pass
            threading.Thread(target=drain, args=(ser,), daemon=True).start()
        t0 = time.time()
        lines = open(a.script).read().splitlines() if a.script else ["wait 20", "shot final", "quit"]
        for ln in lines:
            ln = ln.strip()
            if not ln or ln.startswith("#"):
                continue
            op, _, arg = ln.partition(" ")
            if proc.poll() is not None:
                print("[qemu] processo terminou cedo, rc=", proc.returncode)
                rc = 3
                break
            if op == "wait":
                time.sleep(float(arg))
            elif op == "key":
                hmp.cmd("sendkey " + arg)
                time.sleep(0.12)
            elif op == "type":
                for ch in arg:
                    k = KEYMAP.get(ch, ch.lower() if not ch.isupper() else "shift-" + ch.lower())
                    hmp.cmd("sendkey " + k)
                    time.sleep(0.06)
            elif op == "mouse":
                dx, dy = arg.split()
                hmp.cmd("mouse_move %s %s" % (dx, dy))
                time.sleep(0.08)
            elif op == "click":
                b = {"left": 1, "right": 2}.get(arg or "left", 1)
                hmp.cmd("mouse_button %d" % b)
                time.sleep(0.1)
                hmp.cmd("mouse_button 0")
                time.sleep(0.1)
            elif op == "shot":
                ppm = os.path.join(a.out, a.arch + "_" + arg + ".ppm")
                hmp.cmd("screendump " + ppm)
                time.sleep(0.4)
                ppm_to_png(ppm, ppm[:-4] + ".png")
                print("[qemu] captura", ppm[:-4] + ".png")
            elif op == "serial":
                end = time.time() + a.timeout
                ok = False
                while time.time() < end:
                    try:
                        if arg in open(serial, errors="replace").read():
                            ok = True
                            break
                    except FileNotFoundError:
                        pass
                    time.sleep(0.2)
                print("[qemu] serial '%s': %s" % (arg, "OK" if ok else "NAO ENCONTRADO"))
                if not ok:
                    rc = 2
            elif op == "send":
                if ser:
                    for ch in arg:                                     # devagar: o kernel le a serial por polling
                        ser.sendall(ch.encode())
                        time.sleep(0.01)
                    ser.sendall(b"\r")
                    time.sleep(0.2)
            elif op == "quit":
                break
            if time.time() - t0 > a.timeout * 4:
                print("[qemu] tempo total excedido")
                rc = 4
                break
        try:
            hmp.cmd("quit")
        except Exception:
            pass
    finally:
        try:
            proc.wait(timeout=10)
        except subprocess.TimeoutExpired:
            proc.kill()
        out = proc.stdout.read().decode(errors="replace") if proc.stdout else ""
        if out.strip():
            print("[qemu stdout]", out[-2000:])
        shutil.rmtree(work, ignore_errors=True)
    print("[qemu] serial:", serial)
    sys.exit(rc)


if __name__ == "__main__":
    main()
