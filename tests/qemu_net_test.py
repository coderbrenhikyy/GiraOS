#!/usr/bin/env python3
def _gira_read(*a, **kw):
    with open(*a, **kw) as _rf:
        return _rf.read()

"""Teste de rede de ponta a ponta no QEMU (emulacao de hardware real).

Liga a imagem UEFI de verdade (build/<arch>/EFI/BOOT/*.EFI) no QEMU com uma
virtio-net na rede "user", e confere pela porta serial:
  * a placa e encontrada pelo driver virtio-net;
  * o DHCP do QEMU entrega 10.0.2.15/24, gateway 10.0.2.2, DNS 10.0.2.3;
  * no terminal: rede, ping no gateway, dns, web http:// e web https://
    (TLS 1.3 contra o servidor Python/OpenSSL do hospedeiro, alcancado pelo
    IP 10.0.2.2, com a raiz de teste em /disco/certificados);
  * e tenta a Internet de verdade (dns e https em example.com), so
    registrando o resultado: depende da rede do ambiente.

Com --firmware, o GiraOS e forcado ao modo firmware (giraos.cfg: modo=firmware)
e a mesma bateria passa pela placa de rede do PROPRIO UEFI (protocolo SNP), o
caminho usado quando o teclado/mouse/toque so funcionam pelo firmware (USB sem
virtio, video so por Blt) e em placas reais com driver UEFI.

Uso: tests/qemu_net_test.py <x86_64|arm64> [pasta_saida] [--firmware]
Requer: qemu-system-*, OVMF/AAVMF, fixtures geradas (./build.sh test).
"""
import os, re, shutil, subprocess, sys, tempfile, time

firmware = "--firmware" in sys.argv[1:]
args = [a for a in sys.argv[1:] if a != "--firmware"]
arch = args[0] if len(args) > 0 else "x86_64"
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
out = args[1] if len(args) > 1 else os.path.join(root, "build", "qemu", arch + ("_firmware" if firmware else ""))
fix = os.path.join(root, "build", "fixtures")
os.makedirs(out, exist_ok=True)

ports_file = os.path.join(fix, "tls", "portas.txt")
if os.path.exists(ports_file): os.remove(ports_file)
srv = subprocess.Popen([sys.executable, os.path.join(root, "tests", "tls_server.py"), os.path.join(fix, "tls")])
try:
    for _ in range(100):
        if os.path.exists(ports_file): break
        time.sleep(0.1)
    ports = dict(l.split() for l in _gira_read(ports_file).splitlines() if l.strip())
    disk = tempfile.mkdtemp(prefix="giradisk_")
    os.makedirs(os.path.join(disk, "certificados"))
    shutil.copy(os.path.join(fix, "disk", "certificados", "raiz_teste_ec.der"), os.path.join(disk, "certificados"))
    script = os.path.join(disk, "..", "roteiro_%d.txt" % os.getpid())
    with open(script, "w") as f:
        f.write("\n".join([
            "serial Rede: IPv4",
            "serial Tela: bloqueio", "key ret", "serial Tela: sessao iniciada", "wait 1", "key f4", "wait 2",
            "send rede", "wait 3",
            "send ping 10.0.2.2 -c 2", "wait 5",
            "send dns localhost", "wait 2",
            "send web http://10.0.2.2:%s/" % ports["http"], "wait 6",
            "send web https://10.0.2.2:%s/" % ports["qemu"], "wait 15",
            "send web https://10.0.2.2:%s/grande" % ports["qemu"], "wait 20",
            "shot terminal",
            "send dns example.com", "wait 8",
            "send web https://example.com/", "wait 25",
            "shot internet",
            # v1.9: o historico e verificado com o servidor TLS local (deterministico);
            # example.com depende da Internet real e de proxies de inspecao TLS no caminho.
            "send navegador https://10.0.2.2:%s/" % ports["qemu"], "wait 25",
            "shot navegador_local",
            "key f4", "wait 2",
            "send navegador https://example.com/", "wait 30",
            "shot navegador_internet",
            "key f4", "wait 2",            # F4 devolve o foco ao Terminal (a serial digita na janela em foco)
            "send mem", "wait 4",
            "quit"]) + "\n")
    res = "1280x800"
    cmd = [sys.executable, os.path.join(root, "tools", "qemu_run.py"), arch, out, "--net", "--disk", disk,
           "--script", script, "--timeout", "120", "--res", res]
    # No modo firmware o texto da serial chega pelo ConIn do UEFI como teclas
    # do layout US; teclado=us faz o GiraOS le-las no mesmo layout.
    if firmware: cmd += ["--cfg", "modo=firmware;teclado=us"]
    r = subprocess.run(cmd, capture_output=True, text=True, timeout=900)
    print(r.stdout[-1500:])
    log = open(os.path.join(out, arch + "_serial.log"), errors="replace").read().replace("\r", "")
finally:
    srv.terminate()

checks = [
    ("placa de rede do firmware (SNP) iniciada", r"Rede: rede do firmware UEFI \(SNP") if firmware else
    ("driver virtio-net encontra a placa", r"Rede: virtio-net \(PCI"),
    ("DHCP do QEMU: 10.0.2.15/24, gateway 10.0.2.2, DNS 10.0.2.3", r"Rede: IPv4 10\.0\.2\.15/24 gateway 10\.0\.2\.2 DNS 10\.0\.2\.3 \(DHCP\)"),
    ("comando rede mostra o endereco", r"IPv4\s+10\.0\.2\.15/24"),
    ("dns localhost", r"localhost -> 127\.0\.0\.1"),
    ("web http:// pelo TCP real (pagina do hospedeiro)", r"HTTP 200 .*text/html"),
    ("web https:// com TLS 1.3 e certificado validado", r"TLS 1\.3 · TLS_\w+ · ECDSA P-256"),
    ("https:// de 120 000 bytes", r"HTTP 200 · text/plain · 120000 bytes"),
    ("o sistema responde depois do Navegador (comando mem)", r"Heap kernel\s+\d+ KiB usados"),
]
# Imagem FAT do ESP integra depois da execucao (no modo firmware o Navegador grava o historico nela).
checks_out = [("FAT do ESP integra depois das gravacoes (fsck.fat)", r"ESP: fsck\.fat sem erros|ESP: fsck\.fat ausente")]
if firmware:
    checks_out.append(("historico do Navegador gravado no volume de boot", r"ESP: gravado pelo convidado: giraos_disk/navegador/historico"))
fails = 0
for name, pat in checks:
    ok = re.search(pat, log) is not None
    fails += 0 if ok else 1
    print("  [%s] %s" % ("OK" if ok else "FALHA", name))
for name, pat in checks_out:
    ok = re.search(pat, r.stdout) is not None
    fails += 0 if ok else 1
    print("  [%s] %s" % ("OK" if ok else "FALHA", name))
# O QEMU tem de chegar vivo ao fim do roteiro: qemu_run devolve 3 se o processo
# terminou antes (queda do QEMU ou do convidado), mesmo com as verificacoes acima ja feitas.
ok = r.returncode == 0
fails += 0 if ok else 1
print("  [%s] QEMU chegou ao fim do roteiro (codigo %d)" % ("OK" if ok else "FALHA", r.returncode))
info = [("ping no gateway 10.0.2.2", r"\d+ recebidos, \d+% de perda"),
        ("dns example.com (Internet real)", r"example\.com -> [\d.]+|dns: example\.com: .*"),
        ("https://example.com/ (Internet real)", r"HTTP \d+ .*\n(?:.*\n)*?TLS 1\.3 .*|web: .*")]
for name, pat in info:
    m = re.findall(pat, log)
    print("  [info] %s: %s" % (name, (m[-1].strip().splitlines()[0] if m else "sem resposta")))
print("%d verificacoes, %d falhas (serial: %s)" % (len(checks) + len(checks_out) + 1, fails, os.path.join(out, arch + "_serial.log")))
sys.exit(1 if fails else 0)

