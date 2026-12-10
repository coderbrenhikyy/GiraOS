#!/usr/bin/env python3
"""Teste do nucleo v1.3 no QEMU x86_64 (OVMF) e ARM64 (AAVMF): interrupcoes,
preempcao, SMP, isolamento de falhas, paginacao propria (x86_64) e panico.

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

Rodadas 5 a 7 (ARM64, modo nativo): uma CPU com GICv2; quatro CPUs com GICv3
(PSCI CPU_ON) e o paralelo do Lume; falhas isoladas e panico com duas CPUs.

Uso: tests/qemu_kernel_test.py [pasta_saida]
Requer: qemu-system-x86_64/aarch64, OVMF e AAVMF. Saida: N verificacoes, M falhas.
"""
import os, re, subprocess, sys, tempfile

# [N2] O ganho paralelo medido nao pode passar do numero de nucleos REAIS do
# hospedeiro (TCG multithread: 1 vCPU = 1 thread do host). Com >= 4 nucleos
# (runner do CI) valem os limiares originais; com menos, o limiar e escalado
# para 70% do teto fisico e a saida diz isso — nunca e afrouxado em silencio.
HOST_CPUS = os.cpu_count() or 1
def limiar(original, threads):
    teto = min(HOST_CPUS, threads)
    if teto >= threads or teto * 0.7 >= original:
        return original, ""
    lim = round(max(1.2, teto * 0.7), 2)
    return lim, " [hospedeiro com %d nucleo(s): limiar %.2fx em vez de %.1fx]" % (HOST_CPUS, lim, original)

root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
out = sys.argv[1] if len(sys.argv) > 1 else os.path.join(root, "build", "qemu", "x86_64_nucleo")
os.makedirs(out, exist_ok=True)
results = []


def check(name, ok, detail=""):
    results.append(ok)
    print("  [%s] %s%s" % ("OK" if ok else "FALHA", name, (": " + detail) if detail else ""))


def run(name, script, smp, extra=None, timeout=150, arch="x86_64"):
    d = os.path.join(out, name)
    os.makedirs(d, exist_ok=True)
    fd, path = tempfile.mkstemp(prefix="roteiro_", suffix=".txt")
    with os.fdopen(fd, "w") as f:
        f.write("\n".join(["serial Nucleo:", "serial Tela: bloqueio", "key ret", "serial Tela: sessao iniciada", "wait 1", "key f4", "wait 2"] + script + ["quit"]) + "\n")
    cmd = [sys.executable, os.path.join(root, "tools", "qemu_run.py"), arch, d, "--script", path,
           "--timeout", str(timeout), "--smp", str(smp), "--res", "1280x800"] + (extra or [])
    r = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout * 6)
    os.remove(path)
    log = open(os.path.join(d, arch + "_serial.log"), errors="replace").read().replace("\r", "")
    log = re.sub(r"\x1b\[[0-9;]*[A-Za-z]", "", log)
    print("== %s (%s -smp %s): QEMU codigo %d" % (name, arch, smp, r.returncode))
    return r, log


def hash_rows(seg):
    """Linhas HashFNV do ultimo 'ps' do trecho: [(tempo de CPU em ms, MiB)]."""
    i = max(seg.rfind("CAP     NOME"), seg.rfind("ID      NOME"))
    rows = []
    for m in re.finditer(r"^\d+\s+HashFNV\s+EXECUTANDO\s+[\d.]+\s+(\d+)\s+(\d+) MiB hash", seg[i:] if i >= 0 else "", re.M):
        rows.append((int(m.group(1)), int(m.group(2))))
    return rows


# Regressao (achada no video de demonstracao da v1.3): com a interface presa num
# quadro longo, o teclado so era lido no proximo quadro e a fila do controlador
# (16 bytes no 8042 do QEMU; buffers contados no virtio-input e no HID USB)
# transbordava, sumindo teclas. Agora a thread "Entrada" le a cada 2 ms. O
# roteiro digita uma frase longa pelo teclado emulado enquanto "paralelo teste"
# prende a interface (1 CPU: ~20 s em serie) e confere a frase inteira depois.
FRASE = "teclado-sem-perdas-abcdefghijklmnopqrstuvwxyz-0123456789"
TECLAS_DURANTE_BLOQUEIO = [
    "send paralelo teste", "wait 2",
    "type echo " + FRASE, "key ret",
    "wait 40",
    "send paralelo", "wait 2",
]


def check_teclas(log, pre):
    check(pre + "thread de entrada ativa", "Entrada: thread propria a cada 2 ms" in log)
    ok = re.search(r"^" + re.escape(FRASE) + r"$", log, re.M) is not None
    got = re.findall(r"^(teclado\S*)$", log, re.M)
    check(pre + "frase digitada com a interface presa chega inteira (%d teclas)" % (len(FRASE) + 6), ok,
          "" if ok else "recebido: " + (got[-1] if got else "nada"))


# ---------------------------------------------------------------- 1. uma CPU
r, log = run("smp1", [
    "send cpus", "wait 2",
    "send spawn laco", "wait 1", "send spawn laco", "wait 4",
    "send mem", "wait 3",
    "send cpus", "wait 3",
    "shot uma_cpu_dois_lacos",
    "send paralelo", "wait 2",
] + TECLAS_DURANTE_BLOQUEIO, smp=1, timeout=200)
check("boot com preempcao e paginacao propria (1 CPU)",
      re.search(r"Nucleo: preemptiva, x2?APIC, timer 1000 Hz, 1 CPU online, (XSAVE|FXSAVE) \d+ B; paginacao propria", log) is not None)
check("a interface responde com dois lacos que nunca cedem na mesma CPU (mem)",
      re.search(r"tarefa criada: (?:CAP|ID) \d+[\s\S]*tarefa criada: (?:CAP|ID) \d+[\s\S]*Heap kernel\s+\d+ KiB usados", log) is not None)
lacos = re.findall(r"^\d+\s+Laco\s+normal\s+(?:EXECUTANDO|PRONTA)\s+0\s+([\d.]+)%\s+(\d+)", log, re.M)
check("os dois lacos dividem a CPU 0 (preemptados pelo timer)",
      len(lacos) >= 2 and all(float(p) >= 15 and int(sw) >= 50 for p, sw in lacos[-2:]),
      "uso/trocas " + ", ".join("%s%%/%s" % x for x in lacos[-2:]))
check("com 1 CPU o paralelo fica em serie", "1 CPU online: tudo roda em serie" in log)
check_teclas(log, "")
check("QEMU chegou ao fim do roteiro (1 CPU)", r.returncode == 0)

# ---------------------------------------------------------------- 2. quatro CPUs
r, log = run("smp4", [
    "send cpus", "wait 2",
    "send spawn hash", "wait 6",
    "send ps", "wait 2",
    "send kill 107", "wait 2",   # 7 servicos do kernel ocupam 100-106
    "send spawn hash", "wait 1", "send spawn hash", "wait 1", "send spawn hash", "wait 6",
    "send ps", "wait 2",
    "send cpus", "wait 3",
    "shot quatro_cpus",
    "send mem", "wait 3",
    "send kill 108", "send kill 109", "send kill 110", "wait 2",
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
      len(one) == 1 and len(three) == 3 and speed >= limiar(1.8, 3)[0],
      "1 thread: %s; 3 threads: %s; ganho %.2fx%s" % (one, three, speed, limiar(1.8, 3)[1]))
check("a interface segue respondendo com 4 CPUs ocupadas (mem)", log.rfind("Heap kernel") > log.rfind("spawn hash"))
m = re.search(r"serie (\d+) ms, paralelo (\d+) ms em 4 CPU\(s\)\s+ganho (\d+)\.(\d+)x; estagios em paralelo: (\d+); saida identica a serial \(FNV (0x[0-9A-F]+)\)", log)
check("Lume revelado em paralelo nas 4 CPUs da saida identica a serial (bit a bit)",
      m is not None and int(m.group(5)) >= 10, m.group(0) if m else "sem resultado")
gain = float(m.group(3) + "." + m.group(4)) if m else 0
check("revelacao em paralelo e mais rapida (ganho >= 1,5x com 4 CPUs)", gain >= limiar(1.5, 4)[0], "ganho %.2fx%s" % (gain, limiar(1.5, 4)[1]))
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
check("modo firmware: paralelo fica em serie", "sem nucleo preemptivo (modo firmware): tudo roda em serie" in log)
check("QEMU chegou ao fim do roteiro (firmware)", r.returncode == 0)

# ================================================================ ARM64 (etapa K2)
# Mesma imagem do build (BOOTAA64.EFI) no QEMU virt com AAVMF, modo nativo forcado
# (giraos.cfg), GICv2 (padrao da virt) e GICv3 (gic-version=3).
ARM_CFG = ["--cfg", "modo=nativo;teclado=us"]

# ---------------------------------------------------------------- 5. ARM64, uma CPU (GICv2)
r, log = run("arm64_smp1", [
    "send cpus", "wait 2",
    "send spawn laco", "wait 1", "send spawn laco", "wait 4",
    "send mem", "wait 3",
    "send cpus", "wait 3",
    "shot arm64_uma_cpu_dois_lacos",
    "send paralelo", "wait 2",
] + TECLAS_DURANTE_BLOQUEIO, smp=1, arch="arm64", extra=ARM_CFG, timeout=240)
check("ARM64: boot com preempcao (GICv2, timer virtual 1000 Hz, 1 CPU)",
      re.search(r"Nucleo: preemptiva, GICv2, timer virtual 1000 Hz \(PPI 27\), 1 CPU online", log) is not None)
check("ARM64: a interface responde com dois lacos que nunca cedem na mesma CPU (mem)",
      re.search(r"tarefa criada: (?:CAP|ID) \d+[\s\S]*tarefa criada: (?:CAP|ID) \d+[\s\S]*Heap kernel\s+\d+ KiB usados", log) is not None)
lacos = re.findall(r"^\d+\s+Laco\s+normal\s+(?:EXECUTANDO|PRONTA)\s+0\s+([\d.]+)%\s+(\d+)", log, re.M)
check("ARM64: os dois lacos dividem a CPU 0 (preemptados pelo timer virtual)",
      len(lacos) >= 2 and all(float(p) >= 15 and int(sw) >= 50 for p, sw in lacos[-2:]),
      "uso/trocas " + ", ".join("%s%%/%s" % x for x in lacos[-2:]))
check("ARM64: com 1 CPU o paralelo fica em serie", "1 CPU online: tudo roda em serie" in log)
check_teclas(log, "ARM64: ")
check("QEMU chegou ao fim do roteiro (ARM64, 1 CPU)", r.returncode == 0)

# ---------------------------------------------------------------- 6. ARM64, quatro CPUs (GICv3, PSCI)
r, log = run("arm64_smp4_gicv3", [
    "send cpus", "wait 2",
    "send spawn hash", "wait 1", "send spawn hash", "wait 1", "send spawn hash", "wait 6",
    "send ps", "wait 2",
    "send cpus", "wait 3",
    "shot arm64_quatro_cpus",
    "send mem", "wait 3",
    "send kill 107", "send kill 108", "send kill 109", "wait 2",
    "send paralelo teste", "wait 60",
    "send paralelo", "wait 2",
    "shot arm64_paralelo_lume",
], smp=4, arch="arm64", extra=ARM_CFG + ["--machine", "virt,gic-version=3"], timeout=300)
check("ARM64: os 4 nucleos sobem pelo PSCI CPU_ON (GICv3 com redistribuidores)",
      re.search(r"Nucleo: preemptiva, GICv3, timer virtual 1000 Hz \(PPI 27\), 4 CPUs online \(PSCI (HVC|SMC)\)", log) is not None)
end = log.find("paralelo teste")
end = end if end >= 0 else len(log)
i = log.rfind("CPU  AFIN", 0, end)
busy = {m.group(1): float(m.group(2)) for m in re.finditer(r"^([0-3])\s+\d+\s+online\s+([\d.]+)%", log[i:end] if i >= 0 else "", re.M)}
check("ARM64: tres hashes rodam ao mesmo tempo em tres CPUs (>= 90% cada)",
      len([c for c in ("1", "2", "3") if busy.get(c, 0) >= 90]) == 3, "ocupacao " + str(busy))
check("ARM64: a interface segue respondendo com 4 CPUs ocupadas (mem)", log.rfind("Heap kernel") > log.rfind("spawn hash"))
m = re.search(r"serie (\d+) ms, paralelo (\d+) ms em 4 CPU\(s\)\s+ganho (\d+)\.(\d+)x; estagios em paralelo: (\d+); saida identica a serial \(FNV (0x[0-9A-F]+)\)", log)
check("ARM64: Lume revelado em paralelo nas 4 CPUs da saida identica a serial (bit a bit)",
      m is not None and int(m.group(5)) >= 10, m.group(0) if m else "sem resultado")
gain = float(m.group(3) + "." + m.group(4)) if m else 0
check("ARM64: revelacao em paralelo e mais rapida (ganho >= 1,5x com 4 CPUs)", gain >= limiar(1.5, 4)[0], "ganho %.2fx%s" % (gain, limiar(1.5, 4)[1]))
check("QEMU chegou ao fim do roteiro (ARM64, 4 CPUs)", r.returncode == 0)

# ---------------------------------------------------------------- 7. ARM64, falhas isoladas e panico (GICv2, 2 CPUs)
arm_kinds = [("ud", r"instrucao indefinida \(ARM64\) em PC 0x[0-9A-F]+, codigo 0x2000000"),
             ("gp", r"aborto de dados \(ARM64\) em PC 0x[0-9A-F]+, endereco 0x8000000000000000"),
             ("nulo", r"aborto de dados \(ARM64\) em PC 0x[0-9A-F]+, endereco 0x0,"),
             ("nx", r"aborto de instrucao \(ARM64\) em PC (0x[0-9A-F]+), endereco \1,"),
             ("pilha", r"aborto de dados \(ARM64\) em PC 0x[0-9A-F]+, endereco 0x[0-9A-F]+ \(pagina de guarda: estouro de pilha\)")]
script = []
for k in ("div0", "ud", "gp", "nulo", "nx", "ro", "pilha"):
    script += ["send falha " + k, "wait 2"]
script += ["send ps", "wait 2", "shot arm64_falhas_isoladas",
           "send mem", "wait 2",
           "send stress", "wait 15", "key esc", "wait 1", "key f4", "wait 1",
           "send salvar", "wait 3",
           "send cpus", "wait 2",
           "send falha nucleo", "wait 5",
           "shot arm64_panico"]
r, log = run("arm64_falhas", script, smp=2, arch="arm64", extra=ARM_CFG, timeout=200)
check("ARM64: 2 CPUs online no GICv2", re.search(r"Nucleo: preemptiva, GICv2, .*2 CPUs online", log) is not None)
for k, pat in arm_kinds:
    m = re.search(r"Falha isolada: thread '%s' \(id \d+, CPU \d\): (.*)" % k, log)
    check("ARM64: falha %s isolada so na thread" % k, m is not None and re.search(pat, m.group(0)) is not None,
          m.group(1)[:100] if m else "sem registro")
# v1.13: com o TTBR0 proprio (W^X) a escrita em .rdata gera aborto de dados (permissao, nivel 3);
# a divisao por zero inteira nao gera excecao no ARMv8 (resultado 0, pela arquitetura) e o ps diz isso.
m = re.search(r"Falha isolada: thread 'ro' \(id \d+, CPU \d\): aborto de dados \(ARM64\) em PC 0x[0-9A-F]+, endereco 0x[0-9A-F]+, codigo 0x9600004F", log)
check("ARM64 v1.13: escrita em dado somente leitura gera aborto de permissao (W^X real)", m is not None)
check("ARM64: div0 nao gera excecao (relatado como protecao ausente, sem fingir)",
      len(re.findall(r"^\d+\s+div0\s+EXECUTANDO\s+[\d.]+\s+\d+\s+sem falha \(protecao", log, re.M)) == 1)
check("ARM64: o sistema segue depois das falhas (mem)", re.search(r"FALHOU[\s\S]*Heap kernel\s+\d+ KiB usados", log) is not None)
check("ARM64: suite de estresse passa com threads reais",
      re.search(r"\[OK\] escalonador: \d+ operacoes", log) is not None and "[FALHA]" not in log)
check("ARM64: NVRAM grava pelo SetVariable do firmware com o nucleo preemptivo", "configuracoes gravadas na NVRAM UEFI" in log)
check("ARM64: cpus conta 6 falhas isoladas (ud, gp, nulo, nx, ro e pilha)", re.search(r"Falhas isoladas\s+6 ", log) is not None)
check("ARM64: falha na thread da interface: panico com registradores (sem reiniciar)",
      re.search(r"PANICO DO NUCLEO[\s\S]*BRK, armadilha do compilador \(ARM64\)[\s\S]*thread \"Interface\"[\s\S]*PC 0x[0-9A-F]+ \(imagem\+[\s\S]*X28 0x", log) is not None
      and log.count("Arquitetura: ARM64") == 1)
check("QEMU chegou ao fim do roteiro (ARM64, falhas)", r.returncode == 0)

fails = results.count(False)
print("%d verificacoes, %d falhas (capturas e serial em %s)" % (len(results), fails, out))
sys.exit(1 if fails else 0)

