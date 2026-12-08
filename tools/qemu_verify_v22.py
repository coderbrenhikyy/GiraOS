#!/usr/bin/env python3
"""GiraOS Elite v2.2 — Verificador do boot QEMU (frente desempenho/validacao).

Le o log serial produzido por tools/qemu_run.py e confere os marcadores
que provam (ou nao) o que o boot fez. Nao roda QEMU: so le o log.

Uso: python3 tools/qemu_verify_v22.py <x86_64|arm64|armv7> <saida_dir>
Exit: 0 = todas as verificacoes obrigatorias passaram;
      1 = alguma obrigatoria falhou;
      2 = log serial ausente (boot nao rodou — NAO TESTADO, nao "falhou").

Marcadores (a fonte de cada um esta no codigo citado):
  x86_64:
    OBRIGATORIO boot: "Tela: sessao iniciada"
    OBRIGATORIO wx:   "W^X na imagem, pagina 0 ausente," (a linha W^X e
                      montada em arch/x86_64/kernel_x86.cpp e escrita na
                      serial em kernel_init, logo apos threads_start() —
                      citada por funcao, nao por numero de linha, para nao
                      derivar a cada Passo do lancador)
    OBRIGATORIO guardas: "guardas de pilha)" com N > 0 na mesma linha
  arm64:
    OBRIGATORIO boot: "Tela: sessao iniciada"
    OBRIGATORIO wx:   "TTBR0 proprio (W^X, pag.0," (arch/arm64/kernel_arm64.cpp)
    OBRIGATORIO guardas: "guardas de pilha)" com N > 0 na mesma linha
    OPCIONAL cache:   "Cache ARM64:" (arch/arm64/cache_el1_boot.hpp — so
                      existe apos a integracao do boot ARM64; a ausencia
                      nao reprova o boot, mas e registrada)
    INFO emerg:       pilhas de emergencia (g_emerg, 16 KiB/CPU) nao tem
                      marcador serial proprio; a verificacao aqui e a
                      presenca das guardas. O disparo do estouro (panico
                      "estouro de pilha numa thread do sistema") e
                      destrutivo e fica fora deste verificador.
  armv7:
    OBRIGATORIO boot: "Tela: sessao iniciada"
    (sem W^X: o kernel ARMv7 nao tem paginacao propria — nao afirmar.)
"""

def _gira_read(*a, **kw):
    with open(*a, **kw) as _rf:
        return _rf.read()

import os
import re
import sys

OBRIGATORIO = "OBRIGATORIO"
OPCIONAL = "OPCIONAL"


def check(results, name, cond, detail="", nivel=OBRIGATORIO):
    results.append((name, bool(cond), detail, nivel))
    marca = "OK" if cond else ("FALHA" if nivel == OBRIGATORIO else "AUSENTE (opcional)")
    print(f"  [{marca}] {name}" + (f" ({detail})" if detail else ""))


def main():
    if len(sys.argv) < 3:
        print("uso: qemu_verify_v22.py <x86_64|arm64|armv7> <saida_dir>")
        return 2
    arch, out = sys.argv[1], sys.argv[2]
    log_path = os.path.join(out, f"{arch}_serial.log")
    if not os.path.exists(log_path):
        print(f"[qemu_verify_v22] NAO TESTADO: log serial ausente: {log_path}")
        return 2
    log = _gira_read(log_path, errors="replace").replace("\r", "")
    results = []
    print(f"=== Verificacao QEMU v2.2: {arch} (log: {log_path}, {len(log)} bytes) ===")
    # [P-RING3-1 Passo 5] Estagios de diagnostico (nao mudam o veredito,
    # so dizem onde o boot parou): banner -> bloqueio -> sessao -> W^X.
    check(results, f"QEMU {arch} v2.2: estagio banner do kernel",
          "Arquitetura:" in log,
          "banner presente" if "Arquitetura:" in log else "banner ausente — EFI nao chegou ao kernel",
          nivel=OPCIONAL)
    check(results, f"QEMU {arch} v2.2: estagio tela de bloqueio",
          "Tela: bloqueio" in log,
          "bloqueio presente" if "Tela: bloqueio" in log else "bloqueio ausente — desktop nao chegou ao splash",
          nivel=OPCIONAL)
    check(results, f"QEMU {arch} v2.2: boot UEFI real ate sessao grafica",
          "Tela: sessao iniciada" in log)
    if arch == "x86_64":
        m = re.search(r"W\^X na imagem, pagina 0 ausente, (\d+) guardas de pilha\)", log)
        check(results, f"QEMU {arch} v2.2: W^X na imagem do kernel",
              m is not None, f"linha={'encontrada' if m else 'ausente'}")
        check(results, f"QEMU {arch} v2.2: guardas de pilha presentes (N>0)",
              m is not None and int(m.group(1)) > 0,
              f"N={m.group(1) if m else '?'}")
        if m is None and "tabelas de pagina do firmware" in log:
            print("  [INFO] fallback de paginacao detectado: o kernel seguiu com as "
                  "tabelas do firmware — o motivo esta na linha de status (Nucleo:).")
    elif arch == "arm64":
        m = re.search(r"TTBR0 proprio \(W\^X, pag\.0, (\d+) guardas de pilha\)", log)
        check(results, f"QEMU {arch} v2.2: W^X (TTBR0 proprio)",
              m is not None, f"linha={'encontrada' if m else 'ausente'}")
        check(results, f"QEMU {arch} v2.2: guardas de pilha presentes (N>0)",
              m is not None and int(m.group(1)) > 0,
              f"N={m.group(1) if m else '?'}")
        if m is None and "tabelas de pagina do firmware" in log:
            print("  [INFO] fallback de paginacao detectado: o kernel seguiu com as "
                  "tabelas do firmware — o motivo esta na linha de status (Nucleo:).")
        cm = re.search(r"Cache ARM64: (.+)", log)
        check(results, f"QEMU {arch} v2.2: topologia de cache ARM64 no boot",
              cm is not None, cm.group(1) if cm else "sem integracao do boot ARM64 ainda",
              nivel=OPCIONAL)
        print("  [INFO] pilhas de emergencia ARM64 (16 KiB/CPU, g_emerg): "
              "sem marcador serial proprio; verificacao = guardas acima. "
              "Disparo do estouro nao executado (destrutivo).")
    elif arch == "armv7":
        print("  [INFO] ARMv7: sem paginacao propria/W^X no kernel "
              "(kernel_status = 'multitarefa cooperativa'); so o boot e verificado.")
    else:
        print(f"arquitetura desconhecida: {arch}")
        return 2
    fails = [r for r in results if r[1] is False and r[3] == OBRIGATORIO]
    print(f"{len(results)} verificacoes QEMU v2.2 ({arch}), "
          f"{len(fails)} falhas obrigatorias (saida em {out})")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
