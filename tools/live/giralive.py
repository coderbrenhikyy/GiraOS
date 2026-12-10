#!/usr/bin/env python3
"""giralive — GiraOS ao vivo no QEMU: o ciclo "dev em tempo real" (iniciar, ver a tela, ler o log, clicar, digitar).

Um GiraOS fica rodando em segundo plano (tools/qemu_run.py no modo FIFO); cada subcomando abaixo e curto e
volta na hora, entao da para alternar "olhar -> agir -> olhar" sem reiniciar. Tudo em build/live/ (GIRALIVE_DIR).

  start [--arch x86_64|arm64] [--net] [--res WxH] [--cfg TXT] [--disk PASTA]   sobe o GiraOS (usa build/<arch>/EFI/BOOT; PASTA vira /disco)
  stop                                                           encerra
  status                                                         vivo? tamanho do log e as ultimas linhas
  logs [--all]                                                   so o que chegou na serial desde a ultima leitura
  grep TEXTO                                                     linhas do log (inteiro) com TEXTO
  shot NOME                                                      captura de tela -> build/live/<arch>_NOME.png
  key TECLA | type TEXTO | click [left|right] | toque FX FY      entrada (toque: fracoes 0..1 da tela)
  send TEXTO                                                     digita + Enter na SERIAL (GiraShell; ABNT2/US tanto faz)
  wait S                                                         espera S segundos
  expect TEXTO [S]                                               espera TEXTO aparecer no log (padrao 30 s); sai 1 se nao

Limite: e o QEMU, nao o notebook. Wi-Fi QCA9565 e Bluetooth AR3012 so existem no hardware real.
"""
import os
import signal
import subprocess
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
D = os.environ.get("GIRALIVE_DIR", os.path.join(ROOT, "build", "live"))
FIFO, PID, ARCH, OFF = (os.path.join(D, n) for n in ("cmd.fifo", "pid", "arch", "serial.off"))


def arch():
    return open(ARCH).read().strip() if os.path.exists(ARCH) else "x86_64"


def serial():
    return os.path.join(D, arch() + "_serial.log")


def alive():
    try:
        pid = int(open(PID).read())
        os.kill(pid, 0)
        return pid
    except (OSError, ValueError):
        return 0


def read_serial(start=0):
    try:
        with open(serial(), "rb") as f:
            f.seek(start)
            return f.read().decode(errors="replace")
    except FileNotFoundError:
        return ""


def send(line):
    if not alive():
        sys.exit("giralive: nao ha GiraOS rodando (use: giralive start)")
    for _ in range(50):                     # o qemu_run so abre o FIFO depois de ligar o QEMU
        try:
            fd = os.open(FIFO, os.O_WRONLY | os.O_NONBLOCK)
            break
        except OSError:
            time.sleep(0.2)
    else:
        sys.exit("giralive: o QEMU ainda nao esta lendo comandos (veja build/live/qemu.log)")
    os.write(fd, (line + "\n").encode())
    os.close(fd)


def cmd_start(args):
    if alive():
        sys.exit("giralive: ja esta rodando (use stop antes)")
    a = "x86_64"
    if "--arch" in args:
        a = args[args.index("--arch") + 1]
    extra = []
    for flag in ("--res", "--cfg", "--disk"):
        if flag in args:
            extra += [flag, args[args.index(flag) + 1]]
    if "--net" in args:
        extra.append("--net")
    if a == "x86_64":                       # sem isto o x86_64 nao tem ponteiro absoluto e o "toque" nao move o mouse
        res = extra[extra.index("--res") + 1] if "--res" in extra else "1280x800"
        extra += ["--dispositivos", "-vga none -device bochs-display,xres=%s,yres=%s -device qemu-xhci -device usb-tablet"
                  % tuple(res.split("x"))]
    os.makedirs(D, exist_ok=True)
    for f in (FIFO, OFF):
        if os.path.exists(f):
            os.remove(f)
    for f in os.listdir(D):                 # captura/serial da sessao anterior
        if f.endswith((".png", ".ppm", "_serial.log")):
            os.remove(os.path.join(D, f))
    os.mkfifo(FIFO)
    open(ARCH, "w").write(a)
    p = subprocess.Popen([sys.executable, os.path.join(ROOT, "tools", "qemu_run.py"), a, D, "--script", FIFO,
                          "--timeout", "36000"] + extra, stdout=open(os.path.join(D, "qemu.log"), "w"),
                         stderr=subprocess.STDOUT, start_new_session=True)
    open(PID, "w").write(str(p.pid))
    for _ in range(100):                    # a serial aparece quando o QEMU liga
        if os.path.exists(serial()) or p.poll() is not None:
            break
        time.sleep(0.2)
    if p.poll() is not None:
        sys.exit("giralive: o QEMU nao subiu:\n" + open(os.path.join(D, "qemu.log")).read()[-800:])
    print("giralive: GiraOS (%s) rodando, pid %d. Log: %s" % (a, p.pid, serial()))


def cmd_stop(_):
    pid = alive()
    if pid:
        try:
            send("quit")
            for _ in range(60):
                if not alive():
                    break
                time.sleep(0.2)
        except SystemExit:
            pass
        if alive():
            os.killpg(os.getpgid(pid), signal.SIGTERM)
    print("giralive: parado")


def cmd_status(_):
    print("vivo:", "sim (pid %d)" % alive() if alive() else "nao")
    txt = read_serial()
    print("log: %d bytes" % len(txt.encode()))
    print("\n".join(txt.splitlines()[-8:]))


def cmd_logs(args):
    start = 0 if "--all" in args or not os.path.exists(OFF) else int(open(OFF).read() or 0)
    try:
        size = os.path.getsize(serial())
    except FileNotFoundError:
        size = 0
    if size < start:
        start = 0
    out = read_serial(start)
    open(OFF, "w").write(str(size))
    sys.stdout.write(out if out else "(sem linhas novas)\n")


def cmd_grep(args):
    for ln in read_serial().splitlines():
        if args and args[0] in ln:
            print(ln)


def cmd_shot(args):
    name = args[0] if args else "tela"
    png = os.path.join(D, arch() + "_" + name + ".png")
    if os.path.exists(png):
        os.remove(png)
    send("shot " + name)
    for _ in range(100):
        if os.path.exists(png) and os.path.getsize(png) > 0:
            time.sleep(0.2)
            print(png)
            return
        time.sleep(0.2)
    sys.exit("giralive: a captura nao saiu (a tela ainda nao iniciou?)")


def cmd_expect(args):
    end = time.time() + (float(args[1]) if len(args) > 1 else 30)
    while time.time() < end:
        if args[0] in read_serial():
            print("ok: '%s' apareceu no log" % args[0])
            return
        time.sleep(0.3)
    print("NAO apareceu: '%s'" % args[0])
    sys.exit(1)


def main():
    if len(sys.argv) < 2 or sys.argv[1] in ("-h", "--help"):
        print(__doc__)
        return
    c, args = sys.argv[1], sys.argv[2:]
    table = {"start": cmd_start, "stop": cmd_stop, "status": cmd_status, "logs": cmd_logs, "grep": cmd_grep,
             "shot": cmd_shot, "expect": cmd_expect}
    if c in table:
        table[c](args)
    elif c in ("key", "type", "click", "toque", "aponta", "send", "wait", "mouse", "hmp", "roda"):
        send(c + (" " + " ".join(args) if args else ""))
    else:
        sys.exit("giralive: comando desconhecido '%s' (veja --help)" % c)


if __name__ == "__main__":
    main()
