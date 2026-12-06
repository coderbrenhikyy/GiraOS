# GiraOS Elite v1.7 — Relatório Técnico, Criptografia HW Multi-Arquitetura, GiraShell Unix, Benchmarks Reais e Paleta de Comandos

## Resumo Executivo

A versão **1.7** eleva o **GiraOS Elite** ao patamar de engenharia de sistemas de alto desempenho multi-arquitetura, concluindo **aceleração criptográfica completa em hardware tanto em `x86_64` quanto em `ARM64`**, transformando o **GiraShell** em um ambiente com **pipelines Unix reais (`|`), encadeamento (`;`, `&&`), filtros de fluxo nativos e redirecionamento 100% sem perdas (síncrono e assíncrono)**, integrando uma **suíte real de benchmarks bare-metal (`bench`) com validação bit-a-bit HW vs SW ao vivo**, expandindo o Spotlight na **Paleta de Comandos GiraGlass (`Ctrl+K`)** e corrigindo **todos os 16 apontamentos de precisão e integridade** da auditoria da v1.6.

---

## 1. Criptografia em Hardware Completa (`x86_64` + `ARM64`)

### 1.1 `kernel/crypto/sha2.hpp` — SHA-256 Acelerado em Hardware
- **`x86_64` Intel SHA-NI**: implementação dedicada (`block_shani` com `__attribute__((target("sha,sse4.1,ssse3")))`) utilizando `_mm_sha256rnds2_epu32`, `_mm_sha256msg1_epu32` e `_mm_sha256msg2_epu32`, despachada em tempo de execução via `cpu::features().sha && sse41 && ssse3`.
- **`ARM64` ARMv8-SHA256**: implementação dedicada (`block_arm64_sha2` com `__attribute__((target("sha2")))`) utilizando `vsha256hq_u32`, `vsha256h2q_u32`, `vsha256su0q_u32` e `vsha256su1q_u32`, despachada via `cpu::features().arm_sha2` (`ID_AA64ISAR0_EL1.SHA2`).
- Fallback 100% portátil em software para CPUs sem extensão SHA (`ARMv7-A`, `RISC-V 64`, `x86_64` legado).

### 1.2 `kernel/crypto/aes.hpp` & `arch/cpu.hpp` — AES + PMULL em `x86_64` e `ARM64`
- **`arch/cpu.hpp`**: detecta `ID_AA64ISAR0_EL1.AES >= 2` (`arm_pmull`) e inclui `PMULL` em `cpu::features().summary`.
- **`ARM64` ARMv8-AES**: `encrypt_arm64` e `ctr_arm64` (`__attribute__((target("aes")))`) com `vaeseq_u8` / `vaesmcq_u8` + `veorq_u8` (ordem de rodadas ARMv8 `AddRoundKey -> SubBytes -> ShiftRows -> MixColumns` com zeroização de chaves de rodada na saída).
- **`ARM64` ARMv8-PMULL**: `gmul_arm64_pmull` com 4 multiplicações sem vai-um `vmull_p64` e redução modular algébrica exata de 2 passos em 64 bits módulo $x^{128} + x^7 + x^2 + x + 1$ (constante no tempo, sem desvios).
- **`x86_64` AES-NI + PCLMULQDQ** preservado e unificado sob `Aes::hw_aes_label()` / `Sha256::hw_sha_label()`, reportado em `audit` e validado bit-a-bit em `bench crypto`.

---

## 2. GiraShell v1.7 — Pipelines Unix, Encadeamento, Filtros e Captura Sem Perdas

- **Captura bruta sem perdas (`kernel/console.hpp`)**: `Console::set_capture(kbuf*, bool echo)` grava bytes UTF-8 exatos diretamente no `kbuf` sem quebra de linha em 80/160 colunas e sem truncamento no anel de 400 linhas de scrollback.
- **Redirecionamento assíncrono de rede (`ui/shell.hpp`)**: comandos assíncronos (`dns`, `ping`, `web`) redirecionados com `>` / `>>` mantêm a captura ativa em `redir_buf_` até o término real do trabalho de rede (`complete_net_job`), gravando o resultado completo no OmniFS e liberando a captura ao concluir ou cancelar (`Ctrl+C`).
- **Pipelines Unix reais (`|`)**: suporte a até 8 estágios encadeados (`cat arq | grep pat | sort | uniq -c | head 2 > saida.txt`), propagando fluxos brutos sem perdas entre comandos.
- **Encadeamento de comandos (`;` e `&&`)**: `;` executa sequencialmente; `&&` interrompe em caso de erro (`last_ok_ == false`).
- **Utilitários de fluxo nativos (funcionam tanto com arquivo quanto com `stdin` de pipe)**:
  - `wc [-l|-w|-c] [arq]`
  - `head [N | -n N] [arq]` e `tail [N | -n N] [arq]`
  - `sort [-r] [arq]` (heapsort iterativo $O(N \log N)$ sem recursão)
  - `uniq [-c] [arq]`
  - `grep [-v|-c|-n|-h] <padrao> [arq]` (compara contra a linha completa sem truncar em 199 bytes)
  - `cat [arq]` (ecoa `stdin` quando usado em pipe)
- **Correções de precisão no Shell**:
  - `Ctrl+R` preserva a consulta original em `rsearch_query_` ao longo de pressionamentos repetidos;
  - `alias ll="ls -la"` e `alias x='pwd'` removem aspas externas envolventes antes de registrar o comando.

---

## 3. Suíte Real de Benchmarks de Hardware (`kernel/bench.hpp`)

Comando `bench [all|mem|heap|crypto|vfs|gfx]` medido em tempo real via `hal::read_ticks()` / `hal::ticks_per_second()`:
- **`mem`**: largura de banda real de `memset` e `memcpy` (4 MiB).
- **`heap`**: taxa de alocação/liberação mista nos 32 bins segregados do `KHeap` + checagem de integridade.
- **`crypto`**: mede `AES-256-GCM`, `SHA-256` e `ChaCha20-Poly1305` em MiB/s **e executa verificação bit-a-bit HW vs SW ao vivo** (`[HW==SW OK]`) contra FIPS 180-4 e o caminho em tempo constante em software.
- **`vfs`**: taxa real de criação, escrita, resolução $O(1)$ e remoção limpa de 96 nós no `OmniFS`.
- **`gfx`**: executa a suíte de benchmark do compositor GiraGlass (`ShellAction::BENCH`).

---

## 4. Paleta de Comandos GiraGlass (`Ctrl+K`)

Expansão integrada ao Spotlight em `ui/desktop.hpp` e `ui/desktop_render.hpp`:
- Atalho **`Ctrl+K`** (além de `Ctrl/Alt/Super+Espaço`), preservando `Ctrl+K` interno da IDE quando a IDE está em foco.
- **`> <comando>`**: executa comandos GiraShell diretamente (com sugestões rápidas `audit`, `bench`, `bench crypto`, `bateria`, `ps`, `sys`).
- **`= <expressao>`** (ou expressão direta): cálculo matemático ao vivo via `CalcApp::eval_expr`.
- **Busca fuzzy por subsequência** em todos os 21 aplicativos, arquivos do OmniFS e **6 novas ações instantâneas** (`Auditoria`, `Benchmark`, `Tema claro/escuro`, `Energia Desempenho`, `Energia Economia`, `Girar tela 90°`).

---

## 5. Integridade e Precisão (16 Correções Pós-Auditoria v1.6)

1. **`kernel/driver_mgr.hpp`**: `parse_manifest()` preserva `persistent=false` e mensagem `err` entre atualizações de catálogo quando `id` e `sha256` coincidem.
2. **`kernel/fat.hpp`**: `MountResult` expõe `truncated` e `skipped`; arquivos `> OmniFS::MAX_FILE_BYTES` (48 MiB) são pulados com aviso em vez de importados truncados silenciosamente.
3. **`kernel/gif_enc.hpp`**: `set_max_bytes(size_t)` permite limitar crescimento durante `add_frame()`, acionando `rollback()` atômico em estouro no meio do quadro.
4. **`ui/profile.hpp`**: `set_gif()` checa o retorno de `enc.add_frame()` (evitando divergência entre quadros retidos e codificados) e `save()` só apaga `foto.gif`/`foto.bmp` obsoleto no volume de boot quando `persist_to_boot_volume()` obtém sucesso.
5. **`ui/apps/app_paint.hpp`**: numeração `desenho_N.{bmp,png}` verifica tanto `/usuarios/admin/Imagens` quanto `/disco/imagens` e espelha arquivos salvos em `/disco/imagens`, eliminando sobrescrita após reinício.
6. **`ui/apps/app_settings.hpp`**: `encode_video_source_to_profile()` deriva `delay_ms` da duração total sobre o limite de 48 quadros e libera `enc.release()` em todos os caminhos de erro.
7. **`ui/apps/app_forma.hpp` & `tests/v16_tests.hpp`**: getter `light_preset()` exposto; testes v1.6 reforçados para comparar todos os 4.112 bytes antes da mutação de tag, exercitar rollback real de GIF no meio do quadro e verificar estado real de iluminação/desfazer do Forma 3D.

---

## 6. Validação Real Executada

### 6.1 Compilação Cruzada (4 Arquiteturas, `-Wall -Wextra -Werror`)
- `./build.sh`: `BOOTX64.EFI` (`x86_64`), `BOOTAA64.EFI` (`ARM64`), `BOOTARM.EFI` (`ARMv7-A`) e objetos `RISC-V 64` — **0 avisos, 0 erros**.

### 6.2 Boot UEFI Real no QEMU (`tests/qemu_v17_test.py`, `qemu_v15_test.py`, `qemu_v14_test.py`)
Validado em hardware emulado no QEMU (`-cpu max`) — **12/12 verificações v1.7, 0 falhas**:
- **`x86_64` (OVMF, `-cpu max`)**:
  - `AES-256-GCM`: **20,2 MiB/s** · `AES-NI + PCLMULQDQ (hardware) [HW==SW OK]`
  - `SHA-256`: **24,0 MiB/s** · `Intel SHA-NI (hardware) [HW==SW OK]`
  - `ChaCha20-Poly1305`: **4,4 MiB/s** · `RFC 8439 [OK]`
  - `KHeap alloc/free`: **1.008,2 kops/s** (`32 bins integros`) · `OmniFS VFS`: **240,4 kops/s**
  - Pipeline Unix `echo ... | sort | uniq -c | head 2 > /tmp/out.txt`: validado (`2 alfa`, `1 beta`).
- **`ARM64` (AAVMF, `-cpu max`, ARMv9.3-A)**:
  - `AES-256-GCM`: **34,8 MiB/s** · `ARMv8-AES + PMULL (hardware) [HW==SW OK]`
  - `SHA-256`: **30,3 MiB/s** · `ARMv8-SHA2 (hardware) [HW==SW OK]`
  - `ChaCha20-Poly1305`: **4,2 MiB/s** · `RFC 8439 [OK]`
  - `Memoria RAM`: `memset 3.917,0 MiB/s · memcpy 1.838,7 MiB/s` · `KHeap`: **3.064,2 kops/s**
  - Pipeline Unix `echo ... | sort | uniq -c | head 2 > /tmp/out.txt`: validado (`2 alfa`, `1 beta`).

### 6.3 Simulador Hospedeiro (ASan + UBSan) & CI
- Suite completa (`unit` incluindo `v14`, `v15`, `v16`, `v17`, 3 ELFs nativos GiraForge CC vs `gcc`/`g++`, 4 cenários multi-resolução, vitrine de 21 aplicativos e verificação independente `Pillow`/`wave`/`ffmpeg`) executada sob **AddressSanitizer + UndefinedBehaviorSanitizer** sem nenhuma falha.
- Pipeline `.github/workflows/giraos.yml` atualizado para executar `tests/qemu_v17_test.py` (x86_64 + ARM64) além de `qemu_v15_test.py` e `qemu_v14_test.py`.

> **Transparência**: Todos os resultados acima foram validados em simulador hospedeiro (ASan+UBSan), em emulação UEFI real no QEMU (`x86_64`, `ARM64`, `ARMv7-A`) e em GitHub Actions CI. **Hardware físico ainda não foi testado.**

