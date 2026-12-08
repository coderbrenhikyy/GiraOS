# GiraDev — desenvolvedor autonomo (modelo GGUF) para o GiraOS

**Estado honesto:** o *orquestrador* (`tools/giradev`) esta implementado e testado (11 testes + ensaio ponta a ponta no
repositorio real com o gate `-Werror`). O *modelo* e plugavel e **nao vem embutido**. A execucao dentro do kernel do GiraOS
(sem PC hospedeiro) e a Fase 3 deste plano e **nao existe ainda**.

## 1. A decisao central: cerebro separado do corpo
Um GGUF util para programar (7B–14B, quantizado Q4/Q5) precisa de ~5–10 GB de RAM e muita banda. O Inspiron 5558
(i3-5005U, 2 nucleos, AVX2, DDR3L) so roda com folga modelos de ~1–3B, fracos para editar um kernel. Por isso:

| Camada | Funcao | Onde roda |
| :-- | :-- | :-- |
| **Orquestrador** (`tools/giradev`) | le o `.md`, monta contexto, aplica politica, roda o gate, gera relatorio, promove/desfaz | qualquer lugar com Python (hoje); depois portado para o GiraOS (Forge/`.gapp`) |
| **Cerebro** (GGUF) | so gera texto (blocos de codigo, pesquisas) | `llama-server -m modelo.gguf` no PC forte/NAS/GPU, ou local no notebook (modelo pequeno) |
| **Gate** | compila `-Werror`, ASan+UBSan, QEMU; **o gate decide, nao o modelo** | host de build |

O modelo nunca executa nada: ele propoe; o orquestrador valida. Trocar de modelo (ou de servidor remoto/API) nao muda
nada no resto. Sugestoes para testar (verifique licenca/tamanho atuais antes): familias *Qwen2.5-Coder*, *DeepSeek-Coder*,
*Codestral*; para o notebook, Q4_K_M de 1,5–3B so serve para triagem/relatorio, nao para escrever drivers.

## 2. Fluxo de um trabalho (o que `giradev run` faz hoje)
1. Entrada: um `.md` com **texto (o prompt)** + blocos ```` ## `caminho` ```` com codigo (mesmo formato do `master_md.py`).
2. Copia o repositorio para um *staging* (o repositorio vivo nao e tocado).
3. Blocos do dono sao aplicados (politica + gate valem tambem para eles).
4. Laco do modelo (ate `max_iter`): contexto = lista de arquivos + arquivos citados no prompt → resposta em
   blocos (arquivo inteiro ou `BUSCAR/SUBSTITUIR`, mais confiavel para modelos pequenos) → politica → aplica → **gate**.
   Gate falhou → a saida do compilador volta ao modelo. Pode pedir `PESQUISAR:`/`LER:`.
5. Passou: **promocao tudo-ou-nada** com backup e deteccao de conflito (se um humano mexeu no arquivo, nada e gravado).
6. Relatorio `.giradev/jobs/<id>/relatorio.md` (linha do tempo, arquivos com hash antes/depois, recusas, pesquisas).

Comandos: `python3 -m tools.giradev run entrada.md` · `watch inbox/` (24/7: processa cada `.md` que cair na pasta) ·
`approve <job>` · `rollback <job>` · `report <job>` · `verify` (diario) · `stop` (cria `.giradev/STOP`).

## 3. Trilhos de seguranca (o que impede o "dev 24/7" de brickar o notebook)
- **Escrita so dentro do repositorio**; sem `..`, caminho absoluto, link simbolico, binarios (`.efi/.exe/.bin/.png…`).
- **Nao edita a si mesmo**: `tools/giradev/*`, `giradev.json`, `.giradev/*`, `SECURITY.md`, chaves e `net/roots.hpp` sao negados.
- **Aprovacao humana obrigatoria** (nunca promove sozinho) para: `ec_charge`, `acpi_ec`, `intel_pm`, `battery`, boot/UEFI,
  instalador, AHCI/NVMe/FAT32 de escrita, criptografia, `tools/windows_setup`, `tools/dell_adaptador_id`. (Lista em `policy.py`.)
- **Pesquisa = dado nao confiavel**: allowlist de dominios, cache, HTML limpo, texto cercado por `<<DADO_NAO_CONFIAVEL>>`;
  o `SYSTEM` proibe obedecer instrucoes de la. Defesa em profundidade: mesmo se o modelo for enganado, a politica e o gate
  continuam valendo.
- **Diario encadeado por SHA-256** (`verify` detecta adulteracao), orcamento (iteracoes, tempo, arquivos) e `STOP`.
- **Nunca inventar hardware**: o prompt de sistema manda escrever hipoteses como TODO + modo somente leitura (licao do
  `docs/CARGA-INSPIRON-5558.md`, cujos offsets do EC ainda nao foram confirmados no notebook real).

## 4. "Atualizar em tempo real" — o que e possivel
- **Codigo-fonte:** em tempo real ja (promocao no repositorio ao passar o gate).
- **Aplicativos/UI (`.gapp`, GiraForge):** recarregaveis a quente — Fase 2.
- **Kernel/drivers:** *nao* se faz hot-patch de kernel sem Ring 3 (`docs/PLANO-RING3-EL0.md`). Caminho seguro: compilar
  nova imagem → gravar no **slot B** da ESP → `BootNext` uma vez → o vigia confirma que subiu (`boot ok`) ou o firmware volta
  ao slot A. Combinar com o `GiraFS` CoW (snapshot antes de atualizar).

## 5. Roteiro
| Fase | Entrega | Estado |
| :-- | :-- | :-- |
| 0 | orquestrador host + gate + politica + relatorio + diario | **feito** (`tools/giradev`) |
| 1 | `watch` como servico no PC; modelo GGUF via `llama-server`; fila de backlog (`docs/GAP-PROMPT-MESTRE.md`); QEMU/OVMF no gate | pronto para ligar (falta QEMU no ambiente de build) |
| 2 | cliente no GiraOS: `net/http.hpp` fala com `llama-server` na LAN; painel "GiraDev" (jobs, relatorios, aprovar/desfazer) | a fazer |
| 3 | inferencia GGUF no proprio GiraOS (loader GGUF + kernels AVX2 Q4; modelo pequeno) | a fazer; exige Ring 3 ou servico isolado |
| 4 | slots A/B + `BootNext` + auto-rollback | a fazer |

## 6. Primeiros passos
```sh
llama-server -m seu-modelo.gguf -c 16384 --port 8080      # cerebro (llama.cpp)
python3 -m unittest tests.giradev_test                     # confere o orquestrador
python3 -m tools.giradev run docs/prompts/PROMPT-MESTRE-v4.md   # um trabalho
python3 -m tools.giradev watch inbox/                      # modo 24/7
```
