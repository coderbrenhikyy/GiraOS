#!/usr/bin/env python3
def _gira_read(*a, **kw):
    with open(*a, **kw) as _rf:
        return _rf.read()

"""Teste do NVMe nativo v1.3 (arch/nvme.hpp) no QEMU com firmware UEFI real.

Um disco de dados NVMe (32 MiB, FAT16 criado aqui com mkfs.fat/mtools, com um
texto e 100 KB aleatorios) e ligado ao QEMU ao lado do volume de boot:

  1. x86_64 (q35), modo nativo: o driver identifica o controlador e o
     namespace, le o setor 0 (assinatura do mkfs.fat), "nvme montar" le os
     32 MiB e importa o FAT em /discos/nvme0; o texto aparece igual e o
     SHA-256 do arquivo aleatorio, calculado pelo GiraOS, e igual ao do
     hospedeiro; "nvme teste-escrita confirmo" grava, rele e devolve os 8
     ultimos blocos; no fim o disco no hospedeiro tem o mesmo SHA-256 de antes.
  2. ARM64 (virt), modo nativo: o mesmo roteiro.
  3. x86_64 no modo firmware: o driver nao toca no controlador (e do UEFI).

Uso: tests/qemu_nvme_test.py [pasta_saida]
Requer: qemu-system-x86_64/aarch64, OVMF/AAVMF, mkfs.fat e mtools.
"""
import hashlib, os, re, subprocess, sys, tempfile

root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
out = sys.argv[1] if len(sys.argv) > 1 else os.path.join(root, "build", "qemu", "nvme")
os.makedirs(out, exist_ok=True)
results = []


def check(name, ok, detail=""):
    results.append(ok)
    print("  [%s] %s%s" % ("OK" if ok else "FALHA", name, (": " + detail) if detail else ""))


def sha(path):
    return hashlib.sha256(_gira_read(path, "rb")).hexdigest()


def make_disk(d):
    img = os.path.join(d, "disco_nvme.img")
    if os.path.exists(img):
        os.remove(img)
    with open(img, "wb") as f:
        f.truncate(32 << 20)
    subprocess.run(["mkfs.fat", "-F", "16", "-n", "GIRANVME", img], check=True, capture_output=True)
    txt = os.path.join(d, "leia.txt")
    with open(txt, "w") as _wf:
        _wf.write("Disco NVMe lido pelo driver nativo do GiraOS\n")
    blob = os.path.join(d, "dados.bin")
    with open(blob, "wb") as _wf:
        _wf.write(os.urandom(100000))
    subprocess.run(["mmd", "-i", img, "::/fotos"], check=True)
    subprocess.run(["mcopy", "-i", img, txt, "::/leia.txt"], check=True)
    subprocess.run(["mcopy", "-i", img, blob, "::/fotos/dados.bin"], check=True)
    return img, sha(blob)


def run(name, arch, script, img, cfg, timeout=150, wait_for="Nucleo:"):
    d = os.path.join(out, name)
    os.makedirs(d, exist_ok=True)
    fd, path = tempfile.mkstemp(prefix="roteiro_", suffix=".txt")
    with os.fdopen(fd, "w") as f:
        f.write("\n".join(["serial " + wait_for, "serial Tela: bloqueio", "key ret", "serial Tela: sessao iniciada", "wait 1", "key f4", "wait 2"] + script + ["quit"]) + "\n")
    extra = "-drive if=none,id=nv0,format=raw,file=%s -device nvme,serial=GIRA0001,drive=nv0" % img
    cmd = [sys.executable, os.path.join(root, "tools", "qemu_run.py"), arch, d, "--script", path,
           "--timeout", str(timeout), "--smp", "2", "--res", "1280x800", "--cfg", cfg, "--extra", extra]
    r = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout * 6)
    os.remove(path)
    log = open(os.path.join(d, arch + "_serial.log"), errors="replace").read().replace("\r", "")
    log = re.sub(r"\x1b\[[0-9;]*[A-Za-z]", "", log)
    print("== %s (%s): QEMU codigo %d" % (name, arch, r.returncode))
    return r, log


SCRIPT = [
    "send nvme", "wait 2",
    "send nvme ler 0", "wait 2",
    "send nvme montar", "wait 5",
    "send ls /discos/nvme0", "wait 2",
    "send cat /discos/nvme0/leia.txt", "wait 2",
    "send sha256 /discos/nvme0/fotos/dados.bin", "wait 3",
    "send nvme teste-escrita confirmo", "wait 3",
    "send nvme", "wait 2",
    "shot nvme",
]

for arch in ("x86_64", "arm64"):
    d = os.path.join(out, arch + "_nativo")
    os.makedirs(d, exist_ok=True)
    img, blob_sha = make_disk(d)
    before = sha(img)
    r, log = run(arch + "_nativo", arch, SCRIPT, img, "modo=nativo;teclado=us", timeout=180 if arch == "arm64" else 150)
    tag = "ARM64" if arch == "arm64" else "x86_64"
    check("%s: driver identifica o controlador e o namespace" % tag,
          "NVMe nativo: QEMU NVMe Ctrl, 32 MiB (namespace 1, blocos de 512 B)" in log
          and re.search(r"Capacidade\s+65536 blocos de 512 B = 32 MiB", log) is not None)
    check("%s: setor 0 lido (assinatura do mkfs.fat)" % tag,
          re.search(r"^0000: EB 3C 90 6D 6B 66 73 2E 66 61 74", log, re.M) is not None)
    m = re.search(r"nvme: 32 MiB lidos em (\d+) ms \((\d+) MiB/s\)", log)
    check("%s: nvme montar le o disco e importa o FAT16" % tag,
          m is not None and "nvme montar: FAT16 'GIRANVME' em /discos/nvme0: 2 arquivos, 1 pastas" in log,
          m.group(0) if m else "sem leitura")
    check("%s: texto do disco igual" % tag, re.search(r"^Disco NVMe lido pelo driver nativo do GiraOS\s*$", log, re.M) is not None)
    check("%s: SHA-256 de 100 KB aleatorios igual ao do hospedeiro" % tag, (blob_sha + "  /discos/nvme0/fotos/dados.bin") in log, blob_sha[:16])
    check("%s: escrita gravada, relida e o original devolvido" % tag,
          "padrao gravado e relido igual; conteudo original devolvido e conferido" in log)
    check("%s: contadores sem erro" % tag, re.search(r"gravados 16, erros 0", log) is not None)
    check("%s: disco no hospedeiro intacto depois do teste de escrita" % tag, sha(img) == before)
    check("QEMU chegou ao fim do roteiro (%s)" % tag, r.returncode == 0)

d = os.path.join(out, "x86_64_firmware")
os.makedirs(d, exist_ok=True)
img, _ = make_disk(d)
r, log = run("x86_64_firmware", "x86_64", ["send nvme", "wait 2"], img, "modo=firmware;teclado=us")
check("modo firmware: o NVMe fica com o driver do UEFI", "modo firmware: o disco NVMe e do driver do UEFI" in log)
check("QEMU chegou ao fim do roteiro (firmware)", r.returncode == 0)

fails = results.count(False)
print("%d verificacoes, %d falhas (capturas e serial em %s)" % (len(results), fails, out))
sys.exit(1 if fails else 0)

