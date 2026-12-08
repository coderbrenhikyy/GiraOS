# CHECKLIST — Boot físico do GiraOS Elite v2.2 num notebook real
## (frente desempenho/validacao — PREPARACAO, nao execucao)

**Estado: NAO TESTADO EM HARDWARE FISICO.** Nao ha hardware fisico
neste ambiente; nada abaixo foi executado. Este documento e o roteiro
exato para a primeira sessao de boot fisico, com os criterios de
aceitacao e os valores de referencia para conferir na hora. Quem
executar preenche a coluna "Observado" e anexa o log serial + fotos
da tela; sem isso, o item continua NAO TESTADO.

Maquina de referencia: notebook com **Intel Core i3-5005U**
(Broadwell-U, 2 nucleos / 4 threads, 2,0 GHz), SSD SATA/AHCI, 4–8 GiB
RAM, firmware UEFI (sem Legacy/CSM). A maquina exata pode variar; os
passos sao os mesmos e os valores de referencia mudam conforme o CPU.

## 0. Antes de sair do laboratorio (preparacao)

| # | Passo | Comando / acao | Criterio |
|---|---|---|---|
| 0.1 | Compilar a v2.2 para x86_64 | `./build.sh` (requer clang/lld — ver secao 1 do relatorio) | `build/x86_64/EFI/BOOT/BOOTX64.EFI` existe; build sem avisos (`-Werror`) |
| 0.2 | Gerar a ISO hibrida UEFI | `python3 tools/make_iso.py --arch x86_64 --out dist/giraos-v2.2-x86_64.iso` | ISO existe; `sha256sum` anotado |
| 0.3 | Gravar o pendrive (min. 1 GiB) | `sudo dd if=dist/giraos-v2.2-x86_64.iso of=/dev/sdX bs=4M status=progress conv=fsync` — **conferir o `sdX` com `lsblk` antes; `dd` no disco errado apaga dados** | `lsblk` mostra a particao EFI no pendrive |
| 0.4 | Cabo serial/USB para log (recomendado) | Adaptador USB-serial na porta COM1 do notebook, 115200 8N1, gravando em arquivo no segundo computador | Log vazio antes do boot; a linha `Tela: bloqueio` tem de aparecer |
| 0.5 | Bateria carregada + carregador | Carregar a 100% antes; levar o carregador | A maquina nao pode desligar no meio do teste de bateria (secao 3) |

## 1. Boot UEFI (primeira vez)

| # | Passo | Criterio de aceite | Observado |
|---|---|---|---|
| 1.1 | Entrar no setup UEFI: desativar **Secure Boot** (o BOOTX64.EFI nao e assinado); manter UEFI nativo (sem CSM/Legacy); SATA em **AHCI** (nao RAID/RST — o driver AHCI do GiraOS nao fala RAID) | Setup mostra Secure Boot Off, Boot Mode UEFI, SATA AHCI | |
| 1.2 | Boot pelo pendrive (menu F12 / Boot Override) | Menu do GiraOS aparece (tela de bloqueio) | |
| 1.3 | Passar a tela de bloqueio (Enter) | `Tela: sessao iniciada` no log serial e desktop visivel | |
| 1.4 | Cronometrar o boot | `date +%s.%N` antes de ligar + timestamp da linha `Tela: sessao iniciada` no log serial = tempo de boot real (o unico numero de boot que vale e o medido aqui, nao o do simulador) | Tempo: ___ s |
| 1.5 | Foto da tela + log serial completo | Anexar como evidencia (nao vale "bootou" sem registro) | |

## 2. CPUID folha 4 em processador real (o teste que so existe aqui)

No terminal do GiraOS (F4 ou menu Terminal), rodar:

```
sys
```

O comando `sys` executa `cache::detect()` (CPUID folha 4 /
0x8000001D) e imprime a linha `Cache L1/L2/L3` (ui/shell.hpp,
cmd_sys — hoje so no `#if defined(__x86_64__)`).

Valores de referencia do i3-5005U (Broadwell-U — **confirmar na
maquina; se divergir, o divergente e o que vale, nao esta tabela**):

| Nivel | Esperado (datasheet) | Observado |
|---|---|---|
| L1d | 32 KiB, linha 64 B, 8 vias | |
| L1i | 32 KiB, linha 64 B, 8 vias | |
| L2 | 256 KiB por nucleo, linha 64 B, 8 vias | |
| L3 | 3 MiB compartilhada, linha 64 B | |
| Linha de cache | 64 B | |
| Fabricante | GenuineIntel, familia 6, modelo 61 (0x3D) | |

Criterios de aceite:
- [ ] A linha `Cache L1/L2/L3` aparece e os 4 niveis batem com o
      datasheet (ou a divergencia esta documentada com o CPUID bruto).
- [ ] `bloco_copia` derivado da L2 (L2/4, piso 4 KiB, teto 64 KiB)
      sai 64 KiB para L2 de 256 KiB (ver kernel/cache_tune.hpp).
- [ ] Rodar `bench all` no terminal: AES-NI + SHA-NI tem de aparecer
      como hardware (o i3-5005U tem AES-NI; SHA-NI **nao** — ele e
      de geracoes posteriores: o `audit` tem de dizer SHA escalar
      aqui, e isso e correto, nao falha).
- [ ] Rodar `audit`: sem `FALHA`; anotar o resumo de despacho
      (`memcpy`, AES, SHA, CRC32).

## 3. Bateria — leitura ACPI/SMBIOS (nao inventar porcentagem)

No terminal:

```
bateria
```

O que o comando mostra (arch/battery.hpp + arch/power.hpp):
- Fonte: **UEFI Battery Protocol** (vivo: % e corrente) ou
  **SMBIOS Tipo 22** (estatico: fabricante/capacidade, sem %).
- Sem nenhum dos dois, a resposta honesta e "telemetria
  indisponivel" — nunca uma porcentagem inventada.

| # | Passo | Criterio | Observado |
|---|---|---|---|
| 3.1 | `bateria` com o carregador ligado | Fonte identificada (UEFI ou SMBIOS); estado "carregando" ou "AC" | |
| 3.2 | Desligar o carregador, esperar 60 s, `bateria` de novo | % cai (ou "descarregando"); a fonte continua a mesma | %: ___ |
| 3.3 | Comparar com o SO instalado (Windows/Linux) | % do GiraOS dentro de ±5 p.p. do SO no mesmo instante | SO: ___% / GiraOS: ___% |
| 3.4 | `energia perfil economia` | Taxa cai para 30 Hz (ver qemu_v15_test.py) | |
| 3.5 | `energia perfil equilibrado` | Volta para 60 Hz | |

Se a maquina nao tiver bateria (desktop) ou o firmware nao
expuser nem UEFI Battery Protocol nem SMBIOS Tipo 22, o resultado
correto e "sem bateria detectada" — registrar como tal, nao como
falha do teste.

## 4. AHCI / USB nativo

| # | Passo | Criterio | Observado |
|---|---|---|---|
| 4.1 | `sys` — linha de armazenamento | SSD SATA listado via AHCI (nao via firmware) | |
| 4.2 | Criar arquivo no terminal (`echo ... > /teste.txt`), reboot, ler de volta | Arquivo persiste (escrita AHCI real, nao RAM) | |
| 4.3 | Teclado USB externo + mouse USB | Ambos respondem no desktop (xHCI nativo; UHCI fica no firmware — ver build.sh, secao QEMU) | |
| 4.4 | Pendrive USB com arquivo | Monta e le (modo firmware vs. nativo anotado) | |
| 4.5 | `bench all` — secao de disco | Tempo de leitura/escrita anotado (numero real do SSD, nao do host) | |

## 5. Desktop e apps (fumaca, nao benchmark)

| # | Passo | Criterio | Observado |
|---|---|---|---|
| 5.1 | Abrir o editor de foto e o de video | Janelas abrem (WinId foto=23, video=24 apos a integracao — conferir com o coordenador) | |
| 5.2 | Abrir 3 apps no MINIMO simulado e 12 no MAXIMO | Sem crash, sem OOM (o teste maximo do host nao prova isso no hardware) | |
| 5.3 | Exportar uma foto 1080p | Tempo cronometrado com `date` (comparar com o orcamento: 900/500/300 ms por perfil) | Tempo: ___ ms |
| 5.4 | Uptime de 30 min com o desktop aberto | Sem panico, sem congelamento; anotar RSS se o `sys` mostrar | |

## 6. ARM64 — leitura EL1 (para a sessao com Raspberry Pi / QEMU)

**NAO TESTADO EM HARDWARE FISICO** (nem aqui, nem em QEMU — sem
toolchain neste ambiente). Codigo pronto em
`arch/arm64/cache_el1_boot.hpp`, a integrar pelo coordenador:

1. `build.sh`, passo ARM64: acrescentar `-DGIRAOS_CACHE_ARM64_EL1`.
2. `arch/arm64/hal_arm64.cpp`, no boot, apos `cpu::detect(false)`:
   incluir `cache_el1_boot.hpp` e chamar
   `giraos_cache_arm64_boot(buf, sizeof buf)`.
3. O comando `sys` no ARM64 **hoje nao imprime cache** (o bloco de
   cache em `cmd_sys` e `#if defined(__x86_64__)` — lacuna a cobrir
   na integracao: estender o `sys` para ARM64 com `cache::detect()`).

Na sessao ARM64, conferir na serial a linha:

```
Cache ARM64: <fonte> L1d=... L1i=... L2=... L3=... linha=... B; bloco_copia=... B
```

- Sem a flag, a linha e `EL1 nao ativo ... so CTR_EL0 seria lido` —
  topologia incompleta, nao erro de leitura.
- Com a flag, CLIDR_EL1/CCSIDR_EL1 sao lidos em EL1 (ler em EL0
  geraria excecao — nunca chamar fora do boot EL1).

## 7. Encerramento da sessao

- [ ] Log serial completo salvo (anexar).
- [ ] Fotos da tela de cada `sys` / `bateria` / `audit` salvas.
- [ ] Tabela acima preenchida com os valores observados.
- [ ] Qualquer divergencia dos valores de referencia registrada
      como achado (com o numero observado), nao como "deve ser" — o
      hardware real manda, nao o datasheet.
- [ ] Se algo crashar: foto do panico + ultimas 50 linhas do log
      serial antes de qualquer reboot (o panico some com o reboot).
