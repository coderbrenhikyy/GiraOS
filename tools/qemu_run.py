#!/usr/bin/env python3
"""GiraOS Elite — executor de boot real no QEMU (x86_64 / ARM64 / ARMv7).

Monta uma imagem FAT (mtools) com EFI/BOOT/BOOT*.EFI e, opcionalmente, a pasta
giraos_disk/, liga o QEMU com o firmware UEFI (OVMF/AAVMF), injeta teclas e
movimentos de mouse pelo monitor HMP e grava capturas de tela PNG. Ao final,
confere a FAT (fsck.fat -n) e lista o que o GiraOS gravou nela (modo firmware).

Uso:
  tools/qemu_run.py <arch> <saida_dir> [--disk DIR] [--script ARQ] [--res WxH]
                    [--timeout S] [--extra "args qemu"]
  tools/qemu_run.py <arch> <saida_dir> --iso giraos.iso [--cd-bus ide|scsi|usb]
                    [--dispositivos "args de video e entrada"] [--mem 512] [--smp 1]
  tools/qemu_run.py <arch> <saida_dir> --hd disco.img|disco.qcow2 [--hd-bus virtio|nvme|usb|ide]

--iso/--hd dao boot por uma imagem pronta (tools/make_iso.py) em vez da imagem FAT
montada aqui; --dispositivos troca o video e a entrada padrao (ex.: "-vga std -device
qemu-xhci -device usb-tablet"), para reproduzir emuladores como o Zelicra ou o UTM.

O roteiro (--script) tem um comando por linha:
  wait <segundos>        aguarda
  roda up|down [passos]  roda do mouse (QMP): rola a janela sob o ponteiro
  hmp <linha>            comando do monitor do QEMU (hot-plug: netdev_add user,id=n1 / device_add usb-net,netdev=n1,id=hp1 / device_del hp1)
  key <tecla>            ex.: ret, f2, ctrl-w, a, shift-a, esc, spc
  type <texto>           digita ASCII (letras, numeros, espaco e . / - _)
  mouse <dx> <dy>        movimento relativo
  click [left|right]     clique
  toque <fx> <fy>        toque/clique numa posicao absoluta (fracoes 0..1 da tela),
                         como um tablet USB ou o "toque direto" de um emulador (QMP)
  aponta <fx> <fy>       so move o ponteiro absoluto (QMP)
  shot <nome>            captura <saida_dir>/<nome>.png
  serial <texto>         espera <texto> aparecer na serial (ate o timeout)
  send <texto>           digita <texto> + Enter pela porta serial (COM1/PL011):
                         independe do layout de teclado (ABNT2/US)
  quit                   encerra

Rede (--net): placa virtio-net-pci na rede "user" do QEMU (DHCP 10.0.2.15,
gateway 10.0.2.2, DNS 10.0.2.3). Conexoes TCP para 10.0.2.2:<porta> chegam
ao 127.0.0.1:<porta> do hospedeiro.
"""

def _gira_read(*a, **kw):
    with open(*a, **kw) as _rf:
        return _rf.read()

import os, stat, sys, socket, subprocess, time, shutil, argparse, tempfile

FW = {
    "x86_64": ("/usr/share/OVMF/OVMF_CODE_4M.fd", "/usr/share/OVMF/OVMF_VARS_4M.fd", "BOOTX64.EFI"),
    "arm64":  ("/usr/share/AAVMF/AAVMF_CODE.no-secboot.fd", "/usr/share/AAVMF/AAVMF_VARS.fd", "BOOTAA64.EFI"),
    "armv7":  ("/usr/share/AAVMF/AAVMF32_CODE.fd", "/usr/share/AAVMF/AAVMF32_VARS.fd", "BOOTARM.EFI"),
    # RISC-V: boot nativo pelo OpenSBI (-kernel ELF), sem UEFI nem pflash
    "riscv64": ("/usr/share/qemu/opensbi-riscv64-generic-fw_dynamic.bin", None, "giraos_rv64.elf"),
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


class Qmp:
    """Cliente QMP minimo, so para eventos de entrada absolutos (input-send-event)."""
    def __init__(self, path):
        import json
        self.json = json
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
            raise RuntimeError("QMP indisponivel")
        self.s.settimeout(5)
        self.f = self.s.makefile("rb")
        self.f.readline()                       # saudacao
        self.cmd("qmp_capabilities")

    def cmd(self, execute, arguments=None):
        msg = {"execute": execute}
        if arguments is not None:
            msg["arguments"] = arguments
        self.s.sendall((self.json.dumps(msg) + "\n").encode())
        while True:
            r = self.json.loads(self.f.readline() or b"{}")
            if "return" in r or "error" in r or not r:
                return r

    def abs(self, fx, fy):
        ev = [{"type": "abs", "data": {"axis": "x", "value": int(round(max(0.0, min(1.0, fx)) * 0x7FFF))}},
              {"type": "abs", "data": {"axis": "y", "value": int(round(max(0.0, min(1.0, fy)) * 0x7FFF))}}]
        return self.cmd("input-send-event", {"events": ev})

    def botao(self, down):
        return self.cmd("input-send-event", {"events": [{"type": "btn", "data": {"down": down, "button": "left"}}]})


def ppm_to_png(ppm, png):
    try:
        from PIL import Image
        Image.open(ppm).save(png)
        os.remove(ppm)
    except Exception as e:  # pragma: no cover
        print("aviso: conversao PNG falhou:", e)


def esp_image(esp, img):
    """Imagem FAT da pasta esp (mtools, como em make_iso.py), com 32 MiB livres para o convidado gravar."""
    if not all(shutil.which(c) for c in ("mformat", "mmd", "mcopy")):
        print("[qemu] aviso: sem mtools; ESP pelo vvfat do QEMU (fat:rw)")
        return None
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    import make_iso
    make_iso.montar_esp(esp, img, folga=32 << 20)
    return img


def fat_listing(img):
    """{caminho: (tamanho, sha256)} de todos os arquivos da imagem FAT."""
    import hashlib
    dest = tempfile.mkdtemp(prefix="giraesp_")
    try:
        env = dict(os.environ, MTOOLS_SKIP_CHECK="1")
        subprocess.run(["mcopy", "-s", "-n", "-i", img, "::/*", dest], capture_output=True, env=env)
        res = {}
        for base, _, nomes in os.walk(dest):
            for n in nomes:
                c = os.path.join(base, n)
                d = _gira_read(c, "rb")
                res[os.path.relpath(c, dest).replace(os.sep, "/")] = (len(d), hashlib.sha256(d).hexdigest())
        return res
    finally:
        shutil.rmtree(dest, ignore_errors=True)


def report_esp(img, before):
    """Depois da execucao: integridade da FAT (fsck.fat -n) e o que o convidado gravou nela."""
    if shutil.which("fsck.fat"):
        r = subprocess.run(["fsck.fat", "-n", img], capture_output=True, text=True)
        if r.returncode == 0:
            print("[qemu] ESP: fsck.fat sem erros depois da execucao")
        else:
            print("[qemu] ESP: fsck.fat ENCONTROU ERROS (codigo %d):\n%s" % (r.returncode, (r.stdout + r.stderr)[-1500:]))
    else:
        print("[qemu] ESP: fsck.fat ausente (pacote dosfstools); integridade nao conferida")
    after = fat_listing(img)
    novos = [(c, after[c][0]) for c in sorted(after) if before.get(c) != after[c]]
    for c, n in novos:
        print("[qemu] ESP: gravado pelo convidado: %s (%d bytes)" % (c, n))
    sumiu = [c for c in sorted(before) if c not in after]
    for c in sumiu:
        print("[qemu] ESP: apagado pelo convidado: %s" % c)
    if not novos and not sumiu:
        print("[qemu] ESP: nada gravado pelo convidado")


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
    ap.add_argument("--iso", help="boot por uma ISO (CD-ROM) em vez do volume FAT virtual")
    ap.add_argument("--cd-bus", choices=["ide", "scsi", "usb"], help="barramento do CD (padrao: ide no x86_64, scsi no ARM)")
    ap.add_argument("--hd", help="boot por uma imagem de disco (raw ou .qcow2), sem alterar o arquivo")
    ap.add_argument("--hd-rw", action="store_true", help="grava de verdade na imagem do --hd (ex.: conferir os relatorios GiraOS-Logs)")
    ap.add_argument("--hd-bus", choices=["virtio", "nvme", "usb", "ide"], default="virtio")
    ap.add_argument("--dispositivos", help="substitui os dispositivos padrao de video e entrada")
    ap.add_argument("--hd2", help="disco extra GRAVAVEL (raw), ex.: o disco do Windows simulado do teste de dual boot")
    ap.add_argument("--hd2-bus", choices=["nvme", "virtio", "ide"], default="nvme")
    ap.add_argument("--vars", help="NVRAM UEFI persistente (criada do modelo se nao existir): entradas Boot#### sobrevivem entre execucoes")
    ap.add_argument("--smp", default="2")
    ap.add_argument("--cpu", help="modelo de CPU (padrao: max; ex.: qemu64, cortex-a72)")
    ap.add_argument("--machine", help="tipo de maquina (padrao: q35 no x86_64, virt no ARM)")
    a = ap.parse_args()
    if a.iso and a.hd:
        sys.exit("use --iso ou --hd, nao os dois")
    if (a.iso or a.hd) and (a.disk or a.cfg or a.efi):
        sys.exit("--disk, --cfg e --efi nao valem com --iso/--hd: a imagem ja traz os arquivos")

    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    code, vars_tpl, efi_name = FW[a.arch]
    efi = a.efi or (os.path.join(root, "build", "riscv64", efi_name) if a.arch == "riscv64"
                    else os.path.join(root, "build", a.arch, "EFI", "BOOT", efi_name))
    imagem = a.iso or a.hd
    if imagem and not os.path.isfile(imagem):
        sys.exit("imagem ausente: " + imagem)
    if not imagem and not os.path.exists(efi):
        sys.exit("EFI ausente: " + efi)
    os.makedirs(a.out, exist_ok=True)
    work = tempfile.mkdtemp(prefix="giraqemu_")
    esp_img, esp_before = None, {}
    esp = os.path.join(work, "esp")
    os.makedirs(os.path.join(esp, "EFI", "BOOT"))
    if not imagem:
        shutil.copy(efi, os.path.join(esp, "EFI", "BOOT", efi_name))
    if a.disk:
        shutil.copytree(a.disk, os.path.join(esp, "giraos_disk"))
    if a.cfg:
        with open(os.path.join(esp, "giraos.cfg"), "w") as f:
            f.write(a.cfg.replace(";", "\n") + "\n")
    vars_copy = os.path.join(work, "vars.fd")
    if a.vars:
        vars_copy = os.path.abspath(a.vars)
        if not os.path.exists(vars_copy) and vars_tpl:
            shutil.copy(vars_tpl, vars_copy)
    elif vars_tpl:
        shutil.copy(vars_tpl, vars_copy)
    mon = os.path.join(work, "mon.sock")
    serial = os.path.join(a.out, a.arch + "_serial.log")
    w, h = a.res.split("x")

    if a.arch == "x86_64":
        cmd = ["qemu-system-x86_64", "-machine", a.machine or "q35", "-cpu", a.cpu or "max", "-smp", a.smp]
        dev = ["-vga", "none", "-device", "bochs-display,xres=%s,yres=%s" % (w, h)]
    elif a.arch == "arm64":
        # v1.13: com "-cpu max" o AAVMF 2025.x nao passa do banner no TCG (a emulacao
        # da autenticacao de ponteiros QARMA5 e lenta demais); cortex-a72 tem AES/PMULL/SHA2
        # e inicia em segundos. "max" ainda pode ser pedido com --cpu max.
        cmd = ["qemu-system-aarch64", "-machine", a.machine or "virt", "-cpu", a.cpu or "cortex-a72", "-smp", a.smp]
        dev = ["-device", "ramfb"]
    elif a.arch == "riscv64":
        # ramfb 1280x800 configurado pelo proprio kernel via fw_cfg; entrada pela UART
        cmd = ["qemu-system-riscv64", "-machine", "virt", "-smp", "1", "-bios", code, "-kernel", efi]
        dev = ["-device", "ramfb"]
        if not a.no_virtio:
            dev += ["-device", "virtio-keyboard-pci", "-device", "virtio-tablet-pci"]
    else:
        cmd = ["qemu-system-arm", "-machine", "virt", "-cpu", "cortex-a15", "-smp", "1"]
        dev = ["-device", "ramfb"]
    if a.arch not in ("x86_64", "riscv64"):
        if not a.no_virtio:
            dev += ["-device", "virtio-keyboard-pci", "-device", "virtio-tablet-pci"]
        dev += ["-device", "qemu-xhci", "-device", "usb-kbd", "-device", "usb-mouse"]
    if a.dispositivos is not None:
        import shlex
        dev = shlex.split(a.dispositivos)
    cmd += dev
    pflash_code = os.path.join(work, "code.fd")
    if a.arch == "riscv64":
        cmd += ["-m", a.mem]
    else:
        shutil.copy(code, pflash_code)
    if a.arch not in ("x86_64", "riscv64"):
        # AAVMF exige pflash de 64 MiB
        for p in (pflash_code, vars_copy):
            with open(p, "r+b") as f:
                f.seek(0, 2)
                if f.tell() < 64 << 20:
                    f.truncate(64 << 20)
    if a.arch != "riscv64":
      cmd += ["-m", a.mem,
            "-drive", "if=pflash,format=raw,unit=0,readonly=on,file=" + pflash_code,
            "-drive", "if=pflash,format=raw,unit=1,file=" + vars_copy]
    if a.arch == "riscv64":
        pass
    elif a.iso:
        iso = os.path.abspath(a.iso)
        bus = a.cd_bus or ("ide" if a.arch == "x86_64" else "scsi")
        cd = "if=none,id=cd0,media=cdrom,readonly=on,format=raw,file=" + iso
        if bus == "ide":
            cmd += ["-drive", "media=cdrom,readonly=on,format=raw,if=ide,file=" + iso]
        elif bus == "scsi":
            cmd += ["-device", "virtio-scsi-pci,id=scsi0", "-drive", cd, "-device", "scsi-cd,bus=scsi0.0,drive=cd0"]
        else:
            cmd += ["-device", "qemu-xhci,id=xhcicd", "-drive", cd, "-device", "usb-storage,bus=xhcicd.0,drive=cd0,removable=on"]
    elif a.hd:
        hd = os.path.abspath(a.hd)
        fmt = "qcow2" if hd.endswith(".qcow2") else "raw"
        drv = ("format=%s,file=%s" if a.hd_rw else "format=%s,snapshot=on,file=%s") % (fmt, hd)
        if a.hd_bus == "virtio":
            cmd += ["-drive", "if=virtio," + drv]
        elif a.hd_bus == "ide":
            cmd += ["-drive", "if=ide," + drv]
        elif a.hd_bus == "nvme":
            cmd += ["-drive", "if=none,id=hd0," + drv, "-device", "nvme,serial=giraos,drive=hd0"]
        else:
            cmd += ["-device", "qemu-xhci,id=xhcihd", "-drive", "if=none,id=hd0," + drv, "-device", "usb-storage,bus=xhcihd.0,drive=hd0"]
    else:
        # ESP numa imagem FAT de verdade (mtools), nao no vvfat do QEMU (fat:rw:pasta):
        # no modo firmware o GiraOS grava no volume de boot, e o vvfat do QEMU 8.2
        # estoura a pilha de uma corrotina dele ao ler de volta o que foi gravado
        # (SIGSEGV no proprio QEMU). Sem mtools, volta ao vvfat.
        esp_img = esp_image(esp, os.path.join(work, "esp.img"))
        if esp_img:
            esp_before = fat_listing(esp_img)
            if a.hd2 and a.arch == "x86_64":
                # midia do instalador primeiro (como escolher o pendrive no F12 do notebook)
                cmd += ["-drive", "if=none,id=esp0,format=raw,file=" + esp_img, "-device", "ide-hd,drive=esp0,bootindex=0"]
            else:
                cmd += ["-drive", "format=raw,file=" + esp_img]
        else:
            cmd += ["-drive", "format=raw,file=fat:rw:" + esp]
    if a.hd2:
        d2 = "format=raw,file=" + os.path.abspath(a.hd2)
        if a.hd2_bus == "nvme":
            cmd += ["-drive", "if=none,id=hd2," + d2, "-device", "nvme,serial=WINSSD240,drive=hd2"]
        else:
            cmd += ["-drive", "if=%s,%s" % (a.hd2_bus, d2)]
    qmp_sock = os.path.join(work, "qmp.sock")
    cmd += ["-display", "none", "-monitor", "unix:%s,server,nowait" % mon, "-qmp", "unix:%s,server,nowait" % qmp_sock]
    # Serial: saida direto no arquivo (chardev "file"), entrada por uma FIFO. Antes era um
    # socket com logfile=: quando o socket enchia (cada byte do UART e uma mensagem, e a thread
    # que o esvaziava podia ficar sem CPU com -smp 4), o QEMU gravava no logfile o byte cuja
    # escrita falhou (EAGAIN) e de novo quando o UART o reenviava: letras duplicadas so no
    # registro ("GiraShelll", "88730" no lugar de "8730"), e a saida chegava a parar.
    ser_fifo = os.path.join(work, "serial_entrada.fifo")
    os.mkfifo(ser_fifo)
    ser = os.open(ser_fifo, os.O_RDWR)          # aberta para escrita o tempo todo: o QEMU nunca ve EOF
    cmd += ["-chardev", "file,id=ser0,path=%s,input-path=%s" % (serial, ser_fifo), "-serial", "chardev:ser0"]
    if a.net:
        cmd += ["-netdev", "user,id=n0", "-device", "virtio-net-pci,netdev=n0"]
        # N2: TLS exige entropia de hardware (politica). x86 "-cpu max" tem RDRAND;
        # ARM64 cortex-a72 nao tem FEAT_RNG, entao a rede leva um virtio-rng.
        if "virtio-rng" not in (a.extra or ""):
            cmd += ["-device", "virtio-rng-pci"]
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
        qmp = None
        t0 = time.time()
        # Modo ao vivo (tools/live/giralive.py): --script e um FIFO; os comandos chegam enquanto o QEMU roda.
        # O_RDWR mantem o proprio processo como escritor, entao o FIFO nunca da EOF entre um comando e outro.
        if a.script and stat.S_ISFIFO(os.stat(a.script).st_mode):
            lines = os.fdopen(os.open(a.script, os.O_RDWR), "r")
        else:
            lines = _gira_read(a.script).splitlines() if a.script else ["wait 20", "shot final", "quit"]
        for ln in lines:
            ln = ln.strip()
            if not ln or ln.startswith("#"):
                continue
            op, _, arg = ln.partition(" ")
            if proc.poll() is not None:
                print("[qemu] processo terminou cedo, rc=", proc.returncode)
                # G3-E (Equipe QEMU Verde): o stderr do QEMU — mesclado no
                # stdout pelo stderr=subprocess.STDOUT do Popen — so era
                # impresso no bloco finally (ultimos 2000 caracteres, apos
                # o quit), entao o log do job mostrava o rc sem o motivo.
                # O returncode JA e impresso acima (qemu_run.py:372); a
                # divida real e so o stderr (o motivo da morte precoce).
                # Leitura com prazo (P2-1 seg): poll() != None prova so
                # que o processo morreu, NAO o EOF do pipe — um
                # descendente sobrevivente com o stdout herdado seguraria
                # o EOF e um read() direto bloquearia para sempre, furando
                # o guarda a.timeout * 4 e o finally. communicate(timeout=5)
                # poe o prazo; em TimeoutExpired, kill() e segue-se com
                # "<vazia>". communicate() fecha proc.stdout (provado em
                # host: um read() posterior levanta ValueError) e, no
                # timeout, o read() do finally bloquearia no descendente
                # (provado com select): por isso o pipe e neutralizado
                # aqui (close + None) para o finally pular a leitura
                # (o guarda `if proc.stdout else ""` ja existe la).
                # Efeito cosmetico declarado (P2-3 hon): o "[qemu stdout]"
                # do finally passa a sair vazio no rc 3 — a leitura aqui
                # consome o pipe; o diagnostico muda de lugar, nao duplica.
                # Leitura pos-morte limitada a ~64 KiB (capacidade do pipe).
                try:
                    _saida_b, _ = proc.communicate(timeout=5)
                    _saida = _saida_b.decode(errors="replace")
                except subprocess.TimeoutExpired:
                    try:
                        proc.kill()
                    except Exception:
                        pass
                    _saida = ""
                except Exception:
                    _saida = ""
                try:
                    if proc.stdout is not None:
                        proc.stdout.close()
                except Exception:
                    pass
                proc.stdout = None
                try:
                    if _saida.strip():
                        print("[qemu] saida do QEMU (rc 3):\n%s" % _saida[-2000:])
                    else:
                        print("[qemu] saida do QEMU (rc 3): <vazia>")
                except BrokenPipeError:
                    pass
                rc = 3
                break
            if op == "wait":
                time.sleep(float(arg))
            elif op == "hmp":                       # linha crua do monitor, ex.: device_add usb-net,netdev=n1,id=hp1
                hmp.cmd(arg)
                time.sleep(0.3)
            elif op == "roda":                      # roda do mouse: roda up|down [passos]
                if qmp is None:
                    qmp = Qmp(qmp_sock)
                partes = arg.split()
                bt = "wheel-up" if partes and partes[0] == "up" else "wheel-down"
                for _ in range(int(partes[1]) if len(partes) > 1 else 1):
                    qmp.cmd("input-send-event", {"events": [{"type": "btn", "data": {"down": True, "button": bt}}]})
                    qmp.cmd("input-send-event", {"events": [{"type": "btn", "data": {"down": False, "button": bt}}]})
                    time.sleep(0.08)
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
            elif op in ("toque", "aponta"):
                if qmp is None:
                    qmp = Qmp(qmp_sock)
                fx, fy = (float(v) for v in arg.split())
                qmp.abs(fx, fy)
                time.sleep(0.15)
                if op == "toque":
                    qmp.botao(True)
                    time.sleep(0.12)
                    qmp.botao(False)
                    time.sleep(0.15)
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
                        if arg in _gira_read(serial, errors="replace"):
                            ok = True
                            break
                    except FileNotFoundError:
                        pass
                    time.sleep(0.2)
                print("[qemu] serial '%s': %s" % (arg, "OK" if ok else "NAO ENCONTRADO"))
                if not ok:
                    rc = 2
            elif op == "send":
                if ser is not None:
                    for ch in arg:                                     # devagar: o kernel le a serial por polling
                        os.write(ser, ch.encode())
                        time.sleep(0.01)
                    os.write(ser, b"\r")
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
        if esp_img:
            report_esp(esp_img, esp_before)
        os.close(ser)
        shutil.rmtree(work, ignore_errors=True)
    print("[qemu] serial:", serial)
    sys.exit(rc)


if __name__ == "__main__":
    main()

