#!/usr/bin/env python3
"""Teste do nucleo v1.3 no QEMU x86_64 (OVMF): interrupcoes, preempcao, SMP,
isolamento de falhas, paginacao propria e panico.

Quatro rodadas, cada uma com a imagem UEFI real (build/x86_64/EFI/BOOT/BOOTX64.EFI):

  1. -smp 1: dois "laco" (tarefas que NUNCA cedem a CPU) na mesma CPU da
     interface; a interface tem de continuar respondendo (prova da preempcao
     pelo timer) e os dois lacos tem de dividir a CPU.
  2. -smp 4: os 4 nucleos sobem (INIT-SIPI-SIPI); tres workers rodam ao mesmo
     tempo em tres CPUs diferentes; a vazao do hash com 3 threads e comparada
     com 1 thread (ganho real de paralelismo, medido pelo progresso do trabalho).
  3. -smp 2: as 7 falhas de "falha <tipo>" (#DE, #UD, #GP, ponteiro nulo, NX,
     escrita em .rdata, estouro de pilha na pagina de guarda) isolam so a thread
     culpada; o sistema segue (mem responde, a suite de estresse passa, a NVRAM
     grava pelo SetVariable com as tabelas de pagina novas) e por fim
     "falha nucleo" para tudo com a tela de panico, sem reiniciar.
  4. modo firmware: preempcao desligada (Boot Services sao donos do timer) e
     "spawn laco" e recusado.

Nas rodadas 1, 2 e 4 tambem o paralelismo de dados (kernel/parallel.hpp):
"paralelo teste" revela a mesma imagem no motor do Lume em serie e dividida
entre as CPUs; a saida tem de ser identica bit a bit e, com 4 CPUs, mais rapida.

Uso: tests/qemu_kernel_test.py [pasta_saida]
Requer: qemu-system-x86_64 e OVMF. Saida: N verificacoes, M falhas.
"""
import os, re, subprocess, sys, tempfile

root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
out = sys.argv[1] if len(sys.argv) > 1 else os.path.join(root, "build", "qemu", "x86_64_nucleo")
os.makedirs(out, exist_ok=True)
results = []


def check(name, ok, detail=""):
    results.append(ok)
    print("  [%s] %s%s" % ("OK" if ok else "FALHA", name, (": " + detail) if detail else ""))


def run(name, script, smp, extra=None, timeout=150):
    d = os.path.join(out, name)
    os.makedirs(d, exist_ok=True)
    fd, path = tempfile.mkstemp(prefix="roteiro_", suffix=".txt")
    with os.fdopen(fd, "w") as f:
        f.write("\n".join(["serial Nucleo:", "wait 3", "key ret", "wait 2", "key f4", "wait 2"] + script + ["quit"]) + "\n")
    cmd = [sys.executable, os.path.join(root, "tools", "qemu_run.py"), "x86_64", d, "--script", path,
           "--timeout", str(timeout), "--smp", str(smp), "--res", "1280x800"] + (extra or [])
    r = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout * 6)
    os.remove(path)
    log = open(os.path.join(d, "x86_64_serial.log"), errors="replace").read().replace("\r", "")
    log = re.sub(r"\x1b\[[0-9;]*[A-Za-z]", "", log)
    print("== %s (-smp %s): QEMU codigo %d" % (name, smp, r.returncode))
    return r, log


def hash_rows(seg):
    """Linhas HashFNV do ultimo 'ps' do trecho: [(tempo de CPU em ms, MiB)]."""
    i = seg.rfind("CAP     NOME")
    rows = []
    for m in re.finditer(r"^\d+\s+HashFNV\s+EXECUTANDO\s+[\d.]+\s+(\d+)\s+(\d+) MiB hash", seg[i:] if i >= 0 else "", re.M):
        rows.append((int(m.group(1)), int(m.group(2))))
    return rows


# ---------------------------------------------------------------- 1. uma CPU
r, log = run("smp1", [
    "send cpus", "wait 2",
    "send spawn laco", "wait 1", "send spawn laco", "wait 4",
    "send mem", "wait 3",
    "send cpus", "wait 3",
    "shot uma_cpu_dois_lacos",
    "send paralelo", "wait 2",
], smp=1)
check("boot com preempcao e paginacao propria (1 CPU)",
      re.search(r"Nucleo: preemptiva, x2?APIC, timer 1000 Hz, 1 CPU online, (XSAVE|FXSAVE) \d+ B; paginacao propria", log) is not None)
check("a interface responde com dois lacos que nunca cedem na mesma CPU (mem)",
      re.search(r"tarefa criada: CAP \d+[\s\S]*tarefa criada: CAP \d+[\s\S]*Heap kernel\s+\d+ KiB usados", log) is not None)
lacos = re.findall(r"^\d+\s+Laco\s+normal\s+(?:EXECUTANDO|PRONTA)\s+0\s+([\d.]+)%\s+(\d+)", log, re.M)
check("os dois lacos dividem a CPU 0 (preemptados pelo timer)",
      len(lacos) >= 2 and all(float(p) >= 15 and int(sw) >= 50 for p, sw in lacos[-2:]),
      "uso/trocas " + ", ".join("%s%%/%s" % x for x in lacos[-2:]))
check("com 1 CPU o paralelo fica em serie", "1 CPU online: tudo roda em serie" in log)
check("QEMU chegou ao fim do roteiro (1 CPU)", r.returncode == 0)

# ---------------------------------------------------------------- 2. quatro CPUs
r, log = run("smp4", [
    "send cpus", "wait 2",
    "send spawn hash", "wait 6",
    "send ps", "wait 2",
    "send kill 106", "wait 2",
    "send spawn hash", "wait 1", "send spawn hash", "wait 1", "send spawn hash", "wait 6",
    "send ps", "wait 2",
    "send cpus", "wait 3",
    "shot quatro_cpus",
    "send mem", "wait 3",
    "send kill 107", "send kill 108", "send kill 109", "wait 2",
    "send paralelo teste", "wait 45",
    "send paralelo", "wait 2",
    "send cpus", "wait 2",
    "shot paralelo_lume",
], smp=4, timeout=260)
check("os 4 nucleos sobem (INIT-SIPI-SIPI)",
      re.search(r"Nucleo: preemptiva, x2?APIC, timer 1000 Hz, 4 CPUs online", log) is not None)
online = re.findall(r"^([0-3])\s+\d+\s+online\s+", log, re.M)
check("cpus lista as CPUs 0 a 3 online", set(online) >= {"0", "1", "2", "3"})
busy = {}
end = log.find("paralelo teste")            # a tabela de cpus com os 3 workers ainda vivos
end = end if end >= 0 else len(log)
i = log.rfind("CPU  APIC", 0, end)
for m in re.finditer(r"^([0-3])\s+\d+\s+online\s+([\d.]+)%", log[i:end], re.M):
    busy[m.group(1)] = float(m.group(2))
hot = [c for c in ("1", "2", "3") if busy.get(c, 0) >= 90]
check("tres workers rodam ao mesmo tempo em tres CPUs (>= 90% cada)", len(hot) == 3, "ocupacao " + str(busy))
# Ganho de paralelismo medido pelo trabalho feito: MiB de hash por ms de CPU de cada
# thread (o tempo de CPU do convidado anda com o relogio de parede). Se o QEMU
# rodasse as vCPUs uma de cada vez, cada thread faria ~1/3 do trabalho por ms e a
# soma das 3 taxas daria ~1x a de uma thread sozinha; em paralelo de verdade, ~3x.
k = log.find("tarefa encerrada")
one = hash_rows(log[:k])
three = hash_rows(log[:end])
rate = lambda rows: sum(mib / ms for ms, mib in rows if ms > 0)
speed = rate(three) / rate(one) if one and rate(one) > 0 else 0
check("3 threads de hash fazem mais trabalho por unidade de tempo que 1 (ganho >= 1,8x)",
      len(one) == 1 and len(three) == 3 and speed >= 1.8,
      "1 thread: %s; 3 threads: %s; ganho %.2fx" % (one, three, speed))
check("a interface segue respondendo com 4 CPUs ocupadas (mem)", log.rfind("Heap kernel") > log.rfind("spawn hash"))
m = re.search(r"serie (\d+) ms, paralelo (\d+) ms em 4 CPU\(s\)\s+ganho (\d+)\.(\d+)x; estagios em paralelo: (\d+); saida identica a serial \(FNV (0x[0-9A-F]+)\)", log)
check("Lume revelado em paralelo nas 4 CPUs da saida identica a serial (bit a bit)",
      m is not None and int(m.group(5)) >= 10, m.group(0) if m else "sem resultado")
gain = float(m.group(3) + "." + m.group(4)) if m else 0
check("revelacao em paralelo e mais rapida (ganho >= 1,5x com 4 CPUs)", gain >= 1.5, "ganho %.2fx" % gain)
m = re.search(r"Paralelo\s+3 ajudantes\s+Uso\s+\d+ de \d+ chamadas em paralelo; ([\d.]+)% das linhas feitas pelas ajudantes", log)
check("3 ajudantes (uma por CPU extra) fazem parte das linhas", m is not None and float(m.group(1)) >= 30,
      (m.group(1) + "% das linhas") if m else "sem estado")
check("QEMU chegou ao fim do roteiro (4 CPUs)", r.returncode == 0)

# ---------------------------------------------------------------- 3. falhas isoladas e panico
kinds = [("div0", r"#DE divisao por zero"), ("ud", r"#UD instrucao invalida"), ("gp", r"#GP protecao geral"),
         ("nulo", r"#PF falta de pagina em RIP 0x[0-9A-F]+, endereco 0x0,"),
         ("nx", r"#PF falta de pagina em RIP (0x[0-9A-F]+), endereco \1, codigo 0x11"),
         ("ro", r"#PF falta de pagina em RIP 0x[0-9A-F]+, endereco 0x[0-9A-F]+, codigo 0x3\."),
         ("pilha", r"(?:#DF falha dupla|#PF falta de pagina).*pagina de guarda: estouro de pilha")]
script = []
for k, _ in kinds:
    script += ["send falha " + k, "wait 2"]
script += ["send ps", "wait 2", "shot falhas_isoladas",
           "send mem", "wait 2",
           "send stress", "wait 12", "key esc", "wait 1", "key f4", "wait 1",
           "send salvar", "wait 3",
           "send cpus", "wait 2",
           "send falha nucleo", "wait 5",
           "shot panico"]
r, log = run("falhas", script, smp=2, timeout=180)
for k, pat in kinds:
    m = re.search(r"Falha isolada: thread '%s' \(id \d+, CPU \d\): (.*)" % k, log)
    check("falha %s isolada so na thread (%s)" % (k, pat.split(" ")[0].strip("(?:")),
          m is not None and re.search(pat, m.group(0)) is not None, m.group(1)[:90] if m else "sem registro")
check("ps mostra as 7 threads como FALHOU", len(re.findall(r"^\d+\s+\w+\s+FALHOU\s", log, re.M)) >= 7)
check("o sistema segue depois das 7 falhas (mem)", re.search(r"FALHOU[\s\S]*Heap kernel\s+\d+ KiB usados", log) is not None)
check("suite de estresse passa com threads reais (escalonador preemptivo)",
      re.search(r"\[OK\] escalonador: \d+ operacoes", log) is not None and "[FALHA]" not in log)
check("NVRAM grava pelo SetVariable do firmware com as tabelas de pagina proprias",
      "configuracoes gravadas na NVRAM UEFI" in log)
check("cpus conta 7 falhas isoladas", re.search(r"Falhas isoladas\s+7 ", log) is not None)
check("falha na thread da interface: panico com registradores (sem reiniciar)",
      re.search(r"PANICO DO NUCLEO[\s\S]*#UD instrucao invalida[\s\S]*thread \"Interface\"[\s\S]*RIP 0x[0-9A-F]+ \(imagem\+", log) is not None
      and log.count("Arquitetura: x86_64") == 1)
check("QEMU chegou ao fim do roteiro (falhas)", r.returncode == 0)

# ---------------------------------------------------------------- 4. modo firmware
r, log = run("firmware", ["send spawn laco", "wait 2", "send cpus", "wait 2", "send paralelo", "wait 2"], smp=2,
             extra=["--cfg", "modo=firmware;teclado=us"])
check("modo firmware fica no laco cooperativo", re.search(r"Nucleo: .*\(laco cooperativo\)", log) is not None)
check("modo firmware recusa o laco que travaria o sistema", "spawn laco: exige multitarefa preemptiva" in log)
check("modo firmware: paralelo fica em serie", "sem nucleo preemptivo (modo firmware/ARM64): tudo roda em serie" in log)
check("QEMU chegou ao fim do roteiro (firmware)", r.returncode == 0)

fails = results.count(False)
print("%d verificacoes, %d falhas (capturas e serial em %s)" % (len(results), fails, out))
sys.exit(1 if fails else 0)
