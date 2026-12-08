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
