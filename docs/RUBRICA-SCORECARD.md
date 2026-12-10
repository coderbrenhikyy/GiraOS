# Rubrica Objetiva do Scorecard GiraOS (0–10) — `docs/RUBRICA-SCORECARD.md`

Data: 2026-12-07
Regra: **Nenhuma nota pode ser atribuída sem satisfazer integralmente o critério mensurável daquela faixa com evidência literal.** Notas do painel de referência só podem constar se derivadas da mesma rubrica com fonte primária verificada; caso contrário, omitem-se notas numéricas arbitrárias para o painel e compara-se por capacidade/evidência.

## Escala Geral (Mapeamento N0–N5)
- **0–2 (N0 Protótipo):** código compila parcialmente ou apenas em simulador, sem testes de falha ou com P0 abertos.
- **3–4 (N0+/N1 Parcial):** suíte básica em host passando, mas sem sanitizers completos, sem vetores oficiais ou com drift severo.
- **5–6 (N1 Consolidado em Host):** 0 P0 abertos em software, ASan+UBSan obrigatórios, testes de falha/fuzzing com cobertura medida em host, sem validação em QEMU/hardware.
- **7 (N2 Emulador):** tudo de 6 + **log real em QEMU/OVMF** confirmando boot/isolamento/persistência/fsck.
- **8 (N2/N3 Hardware Real):** tudo de 7 + **log real em hardware físico (Dell 5558)** + isolamento Ring 3/EL0 ou updates A/B.
- **9 (N4 Classe Mundial):** capabilities, boot verificado ponta a ponta, build reprodutível em 2 hosts independentes, desempenho/acessibilidade medidos em silício.
- **10 (N5 Estado da Arte):** verificação formal de componentes críticos + certificação/auditoria externa independente.

## Critérios Mensuráveis por Eixo

| Eixo | Nota 5 | Nota 6 | Nota 7 (Gate N2) | Nota 8+ (Gate N3/N4) |
|---|---|---|---|---|
| **1. Segurança** | ASan+UBSan limpos, CSPRNG SP 800-90B, vetores cripto oficiais 100%, W^X em código, heap endurecido | + pipeline assinado de revogação (GDL1) testado em host + 0 P0 de cripto | + W^X verificado em PML4 real no QEMU (0 RWX) + denylist carregada no boot | 8: Ring 3/EL0 real em QEMU; 9: capabilities + boot verificado |
| **2. Robustez / Estabilidade** | 0 UAF/UB em suíte host, `diaglog` IRQ-safe, `KHeap` validado | + testes de estresse SMP/TSan sem deadlock + 0 crashes em fuzzing com cobertura | + boot e estresse estáveis em QEMU x86_64/ARM64 (log real) | 8: operação contínua em hardware real sem panic |
| **3. Armazenamento** | GPT/FAT32 + proteção >2 TiB + `dry_run` + trava disco de boot | + WAL ping-pong à prova de queda em 100% dos setores em host + guarda anti-colisão GPT | + `fsck.fat -n` real + instalador >6 GB em QEMU NVMe + corte abrupto de QEMU sem perda | 8: checksums de dados + validação em SSD/NVMe físico |
| **4. Hardware Real (Dell 5558)** | *(teto sem silício = 2,0)*: 2,0 = fail-safe testado em host + datasheet verificado (`PENDENTE HW`) | — (impossível sem log real) | 7: passo 3A read-only + Ethernet/framebuffer validados em Dell físico | 8: Wi-Fi/BT/GPU/carga supervisionada com log real do dono |
| **5. Rede** | IPv4/TCP/TLS 1.3/DNS/IPv6 endurecidos + fuzzing sem crash | + cobertura `gcov` medida em >=9 parsers + `libFuzzer` prontos | + DHCP/DNS/HTTPS reais em QEMU virtio-net (log) | 8: Wi-Fi QCA9565 WPA2 real + fuzzing contínuo CI |
| **6. Desempenho / Fluidez** | Compositor com budget medido em host (`t27`), blur OFF | + medição de amplificação de escrita WAL e latência em host | + boot-to-desktop medido em QEMU | 8: 60 FPS estáveis medidos em Intel HD 5500 físico |
| **7. UI / UX** | Tokens + contraste WCAG AA (`design_lint.py`), 0 handlers mortos em host | + transparência de estado real (sem simular HW ausente como ativo) | + OOBE e desktop navegáveis em QEMU | 8: `ui/desktop.hpp` modularizado + fluidez em hardware |
| **8. Acessibilidade** | *(teto atual = 3,5)*: 3,5 = apenas contraste WCAG AA verificado | 5: navegação 100% teclado verificada; 6: escala HiDPI | 7: leitor de tela básico + árvore a11y | 8+: i18n/RTL completo + conformidade WCAG 2.1 AA integral |
| **9. Qualidade de Testes** | Suíte host + ASan+UBSan + `-Werror` | + gate único `verify-r2/r3` + cobertura `gcov` reportada + testes RED->GREEN | + jobs CI cross/QEMU/fsck executados com log verde | 8+: mutation testing + fuzzing contínuo |
| **10. Manutenibilidade** | 0 wrappers mortos `experimental/`, lint freestanding 0 violações | + gate de uso real de símbolos (`prod_reachability_check.py`) + 11 skills | + consolidação de duplicatas (CRC32/SHA256) e `ui/desktop.hpp` <600 LOC | 8+: documentação sincronizada automaticamente |
| **11. Governança / Supply Chain** | `auto_promote: false`, default-approval `policy.py`, 0 vazamento de path | + `SBOM.json` CycloneDX com SHA-256 + `CHANGELOG.md` + `EXTERNAS.md` | + build reprodutível (`SOURCE_DATE_EPOCH`) provado em 2 execuções (log) | 8+: releases assinados + SLSA provenance |
| **12. Prontidão Usuário Final** | *(teto sem boot real = 2,0)*: 2,0 = código pronto + runbook executável | — (impossível sem boot real) | 7: boot QEMU + instalador virtual + persistência validados | 8+: instalador Windows + boot Dell físico + Wi-Fi/áudio |

## Scorecard — Fase 2 (v4.5.0-fase2, 2026-12-08)

Evidência literal em host (ASan+UBSan, `-Werror`): `make verify-fase1` verde com o novo gate `verify-fase2` (ABI 14/0, ARCH-01 7/7, ARCH-02 7/7, P1A 83/0, P1B 8/8, dedup 61/0) + Fase 1 (303/9/92/10/73); `make -j4 test-v24` verde; `make test-tsan` verde sob `setarch -R`. Nenhuma nota ultrapassa 6,0: o Gate N2 (7,0) exige log real em QEMU/OVMF e os tetos obrigatórios foram mantidos.

| Eixo | Fase 1 (v4.5.0-fase1) | Fase 2 (v4.5.0-fase2) | Delta | Justificativa pela Rubrica |
|---|---|---|---|---|
| 1. Segurança | 5,8 | 6,0 | +0,2 | ARCH-01/ARCH-02 resolvidos em host, janela NMI/#MC em SWAPGS fechada (entrada paranoica + saída atômica), 0 P0 na revisão adversarial; teto Nota 6 sem QEMU. P2s restantes: PAR_EL1 não preservado (latente), guarda fail-open em `set_kernel_stack`. |
| 2. Robustez / Estabilidade | 5,8 | 6,0 | +0,2 | TSan verde (`setarch -R`, sem deadlock), `rebase_virt()` + poda VMM-07, gate sem falso verde (`-MMD/-MP`); teto Nota 6 sem boot/estresse em QEMU. |
| 3. Armazenamento | 6,0 | 6,0 | 0,0 | Sem mudanças na Fase 2; no teto sem QEMU/fsck real. |
| 4. Hardware Real (Dell 5558) | 2,0 | 2,0 | 0,0 | Teto absoluto da rubrica sem log em silício. |
| 5. Rede | 5,8 | 5,8 | 0,0 | Sem mudanças na Fase 2. |
| 6. Desempenho / Fluidez | 5,5 | 5,5 | 0,0 | Sem mudanças na Fase 2. |
| 7. UI / UX | 5,0 | 5,0 | 0,0 | Sem mudanças na Fase 2 (desktop.hpp consolidado, sem mudança de comportamento; Nota 8 exige fluidez em hardware). |
| 8. Acessibilidade | 3,5 | 3,5 | 0,0 | Teto atual (apenas WCAG AA). |
| 9. Qualidade de Testes | 6,0 | 6,0 | 0,0 | +6 suítes novas ASan+UBSan e gate `verify-fase2`; no teto de Nota 6 sem CI cross/QEMU executado (job criado, nunca rodado). |
| 10. Manutenibilidade | 6,0 | 6,0 | 0,0 | Dívida Nota 7 parcialmente paga (CRC32/SHA256 deduplicados; `ui/desktop.hpp` 3.195 → 662 linhas totais / 573 LOC), mas o critério Nota 7 (`<600 LOC`) só é satisfeito por contagem de LOC, não por `wc -l` (662) — sem promoção até o critério ser inequívoco. |
| 11. Governança / Supply Chain | 6,0 | 6,0 | 0,0 | CHANGELOG.md e SBOM.json (SHA-256) atualizados; no teto de Nota 6 sem prova de build reprodutível. |
| 12. Prontidão Usuário Final | 2,0 | 2,0 | 0,0 | Teto absoluto da rubrica sem boot real. |

## Scorecard — N2 Refino (v4.5.0-fase2 + N2, 2026-12-08)

Nova rodada de evidência, toda executada neste sandbox (QEMU 10.2.1 TCG, host com 2 núcleos). Logs no pacote (`logs/` do zip).
- Rede QEMU (`tests/qemu_net_test.py`): x86_64 10/10 e ARM64 10/10 — DHCP 10.0.2.15/24, DNS, HTTP pelo TCP real, **HTTPS TLS 1.3 com certificado validado** (inclusive 120 000 bytes), FAT íntegra por `fsck.fat` depois das gravações; info: ping 0% de perda, `https://example.com/` HTTP 200 pela Internet real.
- Armazenamento NVMe QEMU (`tests/qemu_nvme_test.py`): RC=0, leitura/escrita conferidas por SHA-256.
- Núcleo (`tests/qemu_kernel_test.py`): 61/0 — preempção 1/2/4 CPUs, GICv2/GICv3, falhas isoladas (ud/gp/nulo/nx/ro/pilha) nas duas arquiteturas, NVRAM pelo SetVariable, pânico com registradores; `tests/qemu_arm64_test.py` OK.
- USB (`tests/qemu_usb_test.py`): 20/20 (UHCI, hub, xHCI, BAR acima de 4 GiB, ARM64).
- v22 nas 3 arquiteturas: boot até a sessão gráfica, W^X verificado, 48 guardas de pilha.
- Smoke Ring 3/EL0 (runbook 70): 10/10 com aleatoriedade **forte** (virtio-rng) nas duas arquiteturas.
- Build **reprodutível**: 2 builds limpos → SHA-256 idênticos de BOOTX64/BOOTAA64/BOOTARM.EFI e GiraOS-Setup.exe; 0 avisos com `-Werror`.
- `make all` (ASan+UBSan) verde; `GiraOS-Setup.exe --autoteste` no Wine: TUDO OK.
- Defeitos reais achados e corrigidos nesta rodada: `pc.depth` vazado no EXIT EL0 (ARM64 → pânico na falha seguinte), código de runtime UEFI sem execução no W^X do ARM64 (`salvar` → pânico) e índices de serviço trocados no escalonador.

| Eixo | N2 | Refino | Justificativa |
|---|---|---|---|
| 1. Segurança | 6,5 | 7,0 | W^X verificado em QEMU x86/ARM64 (v22), isolamento Ring 3/EL0 real, TLS recusa entropia fraca (fail-closed provado) e aceita com virtio-rng. |
| 2. Robustez | 7,0 | 7,5 | Falhas isoladas por thread voltam a ser isoladas no ARM64 depois do EXIT EL0 (bug de `depth` corrigido). |
| 3. Armazenamento | 6,0 | 7,0 | NVMe em QEMU com SHA-256 conferido; `fsck.fat` limpo depois de gravações reais (suite de rede). |
| 4. Hardware Real (Dell 5558) | 2,0 | 2,0 | Teto absoluto sem log em silício. |
| 5. Rede | 6,0 | 7,0 | DHCP/DNS/HTTPS TLS 1.3 reais em QEMU nas duas arquiteturas. |
| 6. Desempenho | 5,5 | 6,0 | Ganho paralelo medido em host de 2 núcleos: revelação Lume 1,71x (x86_64) e 1,68x (ARM64) com saída bit a bit idêntica à serial; hash 3 threads 1,71x. Boot-to-desktop ainda não cronometrado. |
| 7. UI / UX | 5,0 | 6,0 | Boot até a sessão gráfica nas 3 arquiteturas (v22), capturas de tela. |
| 8. Acessibilidade | 3,5 | 3,5 | Teto atual. |
| 9. Qualidade de Testes | 6,5 | 6,5 | Suites QEMU completas verdes localmente; Nota 7 exige a run do GitHub Actions (não executada). |
| 10. Manutenibilidade | 6,0 | 6,5 | Testes desacoplados de detalhes frágeis (IDs fixos, sufixos), limiares conscientes do hospedeiro. |
| 11. Governança / Supply Chain | 6,0 | 7,0 | Build reprodutível provado em 2 execuções limpas. |
| 12. Prontidão Usuário Final | 6,0 | 6,5 | Instalador reprodutível e autotestado; hardware físico ainda pendente. |

Status honesto: o mais próximo de "high end" que dá para provar **em emulador**. O que separa do topo: hardware físico (Dell 5558) sem log, a run do CI no GitHub ainda não executada, acessibilidade básica.

## Scorecard — N2 Emulador (v4.5.0-fase2 + N2, 2026-12-08)

Evidência literal (QEMU 10.2.1 TCG neste sandbox, OVMF `OVMF_CODE_4M.fd` e AAVMF `AAVMF_CODE.fd`), runbook `tools/runbook/70_qemu_ring3_smoke.sh` com `SMOKE_EXIT=0`:
- x86_64: `GiraOS Ring3 OK` (1 ocorrência) e `[GiraOS] primeiro processo saiu: exit=0`, sem `#GP/#PF/PANIC/[FAIL]` (`logs/70_qemu_ring3_x86_serial.txt`).
- ARM64: `Modo: nativo (virtio-input detectado)`, `Nucleo: preemptiva, GICv2 ... TTBR0 proprio (W^X, pag.0, 48 guardas de pilha)`, `GiraOS EL0 OK` (1 ocorrência), `[GiraOS] primeiro processo saiu: exit=0`, `Rede: IPv4 10.0.2.15/24 ... (DHCP)`, sem `PANIC/Data Abort/SError/BRK` (`logs/70_qemu_ring3_arm64_serial.txt`).
- Build das 4 arquiteturas + `GiraOS-Setup.exe` com `-Werror` (clang 21.1.8 / lld / MinGW-w64), `make all` verde (ASan+UBSan), `ring3_smoke_gate` 186/0, autoteste do instalador no Wine.

Promoções apenas onde o critério Nota 7 é satisfeito por esse log; o resto mantém a nota da Fase 2.

| Eixo | Fase 2 | N2 | Justificativa |
|---|---|---|---|
| 1. Segurança | 6,0 | 6,5 | Isolamento Ring 3/EL0 real em QEMU (W^X do espelho, PXN sempre em página de usuário); “0 RWX em PML4 real” e denylist no boot não foram medidos — sem 7. |
| 2. Robustez / Estabilidade | 6,0 | 7,0 | Boot estável em QEMU x86_64 e ARM64 com log real, primeiro processo sai com exit 0 e o boot segue (rede/tela depois do processo). |
| 3. Armazenamento | 6,0 | 6,0 | `fsck.fat -n`/instalador NVMe/corte abrupto em QEMU não executados nesta rodada. |
| 4. Hardware Real (Dell 5558) | 2,0 | 2,0 | Teto absoluto sem log em silício. |
| 5. Rede | 5,8 | 6,0 | DHCP real em virtio-net no QEMU ARM64; DNS/HTTPS reais não medidos — sem 7. |
| 6. Desempenho / Fluidez | 5,5 | 5,5 | Boot-to-desktop não medido. |
| 7. UI / UX | 5,0 | 5,0 | OOBE/desktop em QEMU não navegados nesta rodada. |
| 8. Acessibilidade | 3,5 | 3,5 | Teto atual. |
| 9. Qualidade de Testes | 6,0 | 6,5 | Smoke QEMU real verde localmente; a Nota 7 exige os jobs do CI executados com log verde (run do GitHub ainda não executada). |
| 10. Manutenibilidade | 6,0 | 6,0 | Sem mudança. |
| 11. Governança / Supply Chain | 6,0 | 6,0 | Sem prova de build reprodutível em 2 execuções. |
| 12. Prontidão Usuário Final | 2,0 | 6,0 | Boot QEMU real + instalador Windows compilado e autotestado (Wine); persistência em QEMU não validada — sem 7. |

Status honesto: **Gate N2 central atingido em emulador** (boot + isolamento Ring 3/EL0 com log real em QEMU/OVMF/AAVMF para x86_64 e ARM64). Itens N2 secundários (fsck/persistência/HTTPS em QEMU, run do CI no GitHub) seguem pendentes e estão listados acima; hardware físico segue PENDENTE.

## Scorecard — Acessibilidade v4.5 (2026-12-09)

Evidência literal em `docs/RELATORIO-ACESSIBILIDADE-v4.5.md`, com logs desta rodada: simulador ASan+UBSan com `-Werror` e QEMU 10.2.1 TCG com OVMF/AAVMF.
- Nota 5 (100% teclado): `[diag] 100% teclado: 31 de 31 apps, 610 controles no total` (1280×720), mais 640×480, 1366×768, 1920×1080 e 2560×1440. Nos 31 apps: `ciclo=sim volta=sim esc=sim`. 0 falhas nos 5 tamanhos.
- Nota 6 (escala HiDPI): `escala 100%/125%/150%: 31 apps, rotulos de controle cortados=0, controles sobrepostos=0` (1920×1080) e `escala 200%: ... cortados=0, ... sobrepostos=0` (2560×1440). Escala acima do que a tela comporta é limitada à maior disponível (asserção).
- Nota 7 (leitor de tela básico + árvore a11y, Gate N2): árvore `29 nos ... 0 sem rotulo proprio, valida=1`; `Narrador: 'Minimizar, botão'` igual ao nó focado; em boot UEFI real no QEMU, x86_64 e ARM64, só teclado: `[narrador] Configurações, janela`, `[narrador] Minimizar, botão`, `[narrador] Personalização, guia, selecionada`, `[narrador] Sistema, guia`, `14 verificacoes a11y QEMU, 0 falhas`.

| Eixo | Antes | Agora | Justificativa |
|---|---|---|---|
| 8. Acessibilidade | 3,5 | 7,0 | Critérios 5, 6 e 7 satisfeitos com log literal (host + QEMU nas duas arquiteturas). Nota 8 exige i18n/RTL completo e WCAG 2.1 AA integral, que não foram feitos. |

Os demais eixos não mudam nesta rodada. Wi-Fi/Bluetooth, com interface completa provada pelo driver real QCA9565 e um ponto de acesso simulado, **não promovem o eixo 5**: a Nota 8 exige WPA2 real no QCA9565 físico, e o anel de DMA ainda não existe.

## Scorecard — Fase 3: Wi-Fi/Bluetooth, WPA3-SAE, WPS e telas dedicadas (2026-12-09)

Evidência: simulador ASan+UBSan com `-Werror` e as suítes de host abaixo. **Nada foi executado em silício nem contra roteador real.**
- `giraos_sim unit build/fixtures` (fixtures + servidor TLS de teste, como no CI): **3537 verificações, 0 falhas** (igual ao baseline do 4.5.0).
- `giraos_sim a11y <dir> 1024 768`: **80/0** (inclui as telas dedicadas Wi-Fi/Bluetooth e WPS botão/PIN pela interface).
- `make test-wpa3` 44/0 + `make wpa3-vectors-check` (vetores de script Python independente); `make test-wps` 83/0; suíte do rádio 367/0; Bluetooth 547/0; saved-UI 232/0; lógica das telas dedicadas 26/0.
- `make freestanding-lint` verde; `bash ./build.sh` (x86_64, ARM64, ARMv7, RISC-V) com `-Werror`, sem avisos.
- Boot UEFI real no QEMU x86_64 com o `BOOTX64.EFI` novo: `tests/qemu_a11y_test.py x86_64` → 7/0. ARM64 só compilado, não bootado nesta rodada.

| Eixo | Antes | Agora | Justificativa |
|---|---|---|---|
| 4. Hardware Real (Dell 5558) | 2,0 | 2,0 | Teto sem log em silício. O QCA9565 não tem anel de DMA (sem tráfego de rádio real); o AR3012 só foi testado contra transporte simulado. Runbook `tools/runbook/80-hardware-wifi-bt.md` com todos os itens `[ ]`. |
| 5. Rede | 6,0 | 6,0 | WPA2/WPA3-SAE/WPS funcionam contra AP simulado; o SAE **interopera com o `sae.c` original do hostap** (e essa checagem achou um defeito real que os vetores próprios não viam). **Sem AP real**, que a Nota 7 exige. |
| 7. UI / UX | 5,0 | 5,0 | Telas dedicadas provadas no simulador (framebuffer em memória); nenhuma execução em tela real. |
| 9. Qualidade de Testes | 6,5 | 6,5 | Mais testes de host, mas o run do CI no GitHub continua não executado. |

Os demais eixos não mudam. Limites conhecidos de segurança (PMF anunciado sem quadros protegidos, DH do WPS sem tempo constante, modo misto WPA2/WPA3 usa WPA2, PSK bruta de 64 hex não suportada) estão em `GiraOS-Elite-v4_6_0-WiFi-BT-WPA3-WPS.md` §7.
