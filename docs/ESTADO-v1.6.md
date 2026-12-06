# GiraOS Elite v1.6 — Aceleração Criptográfica em Hardware, S-Box Tempo Constante e 17 Correções de Integridade

Este documento registra com total transparência **todas as correções estruturais, otimizações reais e validações da v1.6**, mantendo a separação rigorosa entre os três ambientes:

- **Simulador hospedeiro** (`./build.sh test` e GitHub Actions CI): núcleo + compositor + pilha de rede/TLS + aplicativos compilados em Linux sob **AddressSanitizer (ASan)** e **UndefinedBehaviorSanitizer (UBSan)**;
- **QEMU** (`tests/qemu_v15_test.py`, `tests/qemu_v14_test.py`): binários UEFI reais (`BOOTX64.EFI`, `BOOTAA64.EFI`, `BOOTARM.EFI`) em hardware emulado (`OVMF` / `AAVMF` / `AAVMF32`);
- **Hardware físico**: **nenhum teste em hardware físico real foi executado nesta rodada**.

Histórico das rodadas anteriores: [ESTADO-v1.5.md](ESTADO-v1.5.md), [ESTADO-v1.4.md](ESTADO-v1.4.md), [ESTADO-v1.3.md](ESTADO-v1.3.md) e [ESTADO-v1.2.md](ESTADO-v1.2.md).

---

## 1. Resumo de verificação (v1.6)

| Verificação | Resultado | Ambiente |
|---|---|---|
| Compilação cruzada `-Wall -Wextra -Werror` (`./build.sh`) | **4/4 alvos limpos, 0 avisos**: `BOOTX64.EFI`, `BOOTAA64.EFI`, `BOOTARM.EFI` e objetos `riscv64` (`RV64GC`) | Compilação (`clang++` + `lld`) |
| Testes unitários + Red-Team + Fuzzing + v1.6 (`unit`) | **1.124 aprovadas, 0 falhas** (+19 verificações em `tests/v16_tests.hpp`: S-box GF(2⁸) 256/256, NIST AES-128/256-GCM SW==HW, ChaCha20/SHA, GUID bateria, FAT DAG bomb, GIF rollback, archive `./`, driver HTTPS/SHA-256/persistência, Calc/Studio/Shell/Forma/Profile/Paint) | Simulador (ASan + UBSan) |
| ELFs `x86_64` nativos gerados pelo GiraForge CC | **3/3 idênticos ao `gcc`/`g++`** (`c_app`, `c_torture`, `conta_cpp`) | Execução nativa Linux |
| Cenários de desktop em 4 resoluções (`640×480` até `3840×2160`) | **4 × 53 = 212 aprovadas, 0 falhas** | Simulador (ASan + UBSan) |
| Vitrine `1280×720` (`v01..v95`) + decodificadores independentes (`Pillow`, `wave`, `ffmpeg`) | **254 aprovadas, 0 falhas** — JPEG/PNG PSNR `40,4 dB`, WAV `44,1 kHz` RMS `4434`, MP4 `216` quadros H.264 + FLAC `432.000` amostras bit-a-bit idênticos ao `ffmpeg`, GIF animado `160×160` (`10` quadros) | Simulador (ASan + UBSan) |
| QEMU v1.5 (`tests/qemu_v15_test.py`) | **5/5 aprovadas, 0 falhas** — `audit` confirma `Cripto AES: AES-NI + PCLMULQDQ (hardware) · S-box CT GF(2^8)` | QEMU (`x86_64` OVMF + Intel e1000) |
| QEMU v1.4 (`tests/qemu_v14_test.py`) | **9/9 aprovadas, 0 falhas** — Intel e1000, IPv6, auto-driver HTTP+SHA-256 e boot real `ARMv7-A` 32 bits (`AAVMF32`) | QEMU (`x86_64` + `armv7`) |
| GitHub Actions CI (`.github/workflows/giraos.yml`) | Build 4 arquiteturas + ISOs UEFI + imagem SD Raspberry Pi + ASan/UBSan + QEMU real | GitHub Actions (`ubuntu-24.04`) |
| Hardware físico | **Não testado** | — |

---

## 2. Aceleração Criptográfica em Hardware & Tempo Constante Real

- **AES-128/256 e AES-GCM (`kernel/crypto/aes.hpp`, `arch/cpu.hpp`)**:
  - **Eliminada a S-box em tabela vulnerável a *cache-timing***: substituída por inversão algébrica em GF(2⁸) (`x^254 + afim`) com quadrado linear em GF(2⁸) sem laços — **zero acessos de memória indexados por segredos**, verificada em **256/256 bytes** contra FIPS 197.
  - **Despacho em tempo de execução para hardware `x86_64`**:
    - **AES-NI** (`aesenc` / `aesenclast`) quando `cpu::features().aes == true`;
    - **PCLMULQDQ** (multiplicação *carry-less* em GF(2¹²⁸) com redução Gueron) quando `cpu::features().pclmul && ssse3` (nova detecção de `CPUID.01H:ECX[1]` em `arch/cpu.hpp`).
  - **GHASH fallback em software**: tabela Shoup de 4 bits (`H * 0..15`) com seleção em tempo constante por máscaras (32 passos em vez de 128, zero indexação secreta) para `ARM64`, `ARMv7-A`, `RISC-V 64` e `x86_64` sem PCLMULQDQ.
- **ChaCha20-Poly1305 (`kernel/crypto/chacha.hpp`)**: pré-carga única do estado chave/nonce fora do laço de blocos e XOR em blocos de 64 bits (`uint64_t`) com zeroização final completa.
- **SHA-256 / SHA-512 (`kernel/crypto/sha2.hpp`)**: leitura de palavras via `__builtin_bswap32`/`__builtin_bswap64`, preenchimento em tiro único em `final()` (eliminando o laço byte a byte) e zeroização do buffer interno ao encerrar.
- **Compositor (`ui/compositor.hpp`, `ui/pixel_ops.hpp`)**:
  - `pix::blend_mask()`: salto de 4 bytes nulos por vez em máscaras de cobertura de glifos + caminho rápido para 4 bytes sólidos (`0xFFFFFFFF`).
  - `Compositor::vgradient()`: recorte imediato contra `clip_` antes de iterar linhas.
  - `Compositor::text()`: descarte imediato de rasterização/blit para linhas fora da faixa vertical de `clip_` e glifos além da borda direita, preservando o avanço exato retornado.

### Throughput medido (Linux `x86_64`, `-O2`, blocos de 1 MiB)

| Primitiva | Desempenho medido |
|---|---|
| `AES-256-GCM` software (S-box CT GF(2⁸) linear sq + Shoup 4-bit CT) | `0,86 MiB/s` |
| `AES-256-GCM` hardware (**AES-NI + PCLMULQDQ**) | **`249,90 MiB/s` (`289,8×` mais rápido)** |
| `ChaCha20-Poly1305` (estado pré-carregado + XOR 64 bits) | **`254,79 MiB/s`** |
| `SHA-256` (`bswap` + padding em tiro único) | **`153,60 MiB/s`** |

---

## 3. 17 Correções de Integridade, Segurança e Funcionalidade

### Boot, HAL e Arquiteturas
1. **`include/efi.hpp`**: corrigido `EfiGuid::BATTERY_CHARGING` para o GUID oficial documentado do `EFI_BATTERY_CHARGING_PROTOCOL` (`...ce, 0x57, 0xcd, 0xb9` em vez de `0xeb, 0xf9`).
2. **`boot/uefi_boot.cpp`**: adicionado ramo `#elif defined(__riscv)` em `current_stack_pointer()` e `detect_cpu_identity()` definindo `info.arch = CpuArch::RISCV64` (antes caía em `UNKNOWN` → tag `"x86_64"`).
3. **`hal::delete_boot_file()` nas 5 HALs (`arch/hal.hpp`, `arch/efi_fw.hpp`, `hal_x86.cpp`, `hal_arm64.cpp`, `hal_arm32.cpp`, `hal_riscv64.cpp`, `hal_host.cpp`)**: remoção real de arquivos no volume de boot UEFI via `EFI_FILE_PROTOCOL::Delete` com validação estrita anti-*path traversal*, mais helpers `delete_from_boot_volume()` e `persist_bytes_to_boot_volume()` em `ui/app_base.hpp`.

### Núcleo, Parsers e Gerenciador de Drivers
4. **`kernel/fat.hpp`**: adicionado teto `MAX_DIRS = 16384` e tabela hash aberta global de clusters de diretório visitados (`VISIT_BUCKETS = 32768`), neutralizando ataques de grafo DAG *many-to-one* (`16^32` visitas em 33 clusters).
5. **`kernel/gif_enc.hpp`**: *rollback* atômico de `out_.size` (e terminador NUL) em `add_frame()` em caso de falha/OOM, garantindo que `finish()` nunca publique um quadro truncado/corrompido.
6. **`kernel/archive.hpp`**: normalização de segmentos `.` (`./arq.txt`, `sub/./arq.txt`, `./`) antes da validação de segurança — arquivos `tar -cf x.tar .` extraem sem falhas, mantendo o bloqueio rigoroso de `..`, barras iniciais, `\` e caracteres de controle.
7. **`kernel/driver_mgr.hpp` (4 correções)**:
   - `start_sync()` agora verifica `busy()` antes de alterar estado ou cancelar transferências em curso;
   - **CWE-345**: política de transporte autenticada (`is_trusted_url()`) exigindo **HTTPS** para catálogos e pacotes remotos (permitindo HTTP apenas em hosts locais `127.0.0.1` / `localhost` / `10.0.2.2` / `[::1]` ou mediante `allow_insecure_http(true)`);
   - `is_installed_on_fs()` agora calcula e compara o **SHA-256 real** do `.gdrv` local com o do catálogo, permitindo atualizações (`v1 → v2`) sob o mesmo ID;
   - `install_verified_bytes()` verifica o retorno de `create_bin`/`write_bin` antes de aplicar diretivas e sinaliza explicitamente quando o pacote ficou apenas em RAM por falha no volume de boot.

### Aplicativos e Interface
8. **`ui/apps/app_calc.hpp`**: guarda contra overflow em divisão assinada `INT64_MIN / -1` no modo Programador HEX (eliminando UB/`SIGFPE`).
9. **`ui/apps/app_paint.hpp`**: exportações BMP/PNG agora persistem de verdade no volume de boot em `imagens/desenho_N.{bmp,png}` (mantendo a cópia em `/usuarios/admin/Imagens/`) e reportam com precisão se houve persistência em disco ou apenas RAM.
10. **`ui/apps/app_revela.hpp`**: ao dar *wrap* no loop In/Out em velocidade normal (`1×`), o áudio de prévia reinicia sincronizado a partir de `in_mark_` via `restart_audio()`.
11. **`ui/apps/app_settings.hpp`**: troca atômica por imagem temporária em `load_video_preview_frame()`, preservando a prévia atual e `vid_start_s_` caso a decodificação/alocação falhe (sem divisão por zero no próximo render) e exibindo aviso para pacotes de driver não persistentes.
12. **`ui/apps/app_studio.hpp`**: corrigida a truncagem UTF-8 em `safe()` para preservar caracteres multibyte finais completos (ex.: `Café.gstudio` não é mais truncado para `Caf.gstudio`), removendo bytes apenas quando o limite de buffer corta uma sequência ao meio.
13. **`ui/profile.hpp`**: substituir um avatar animado (`foto.gif`) por estático (`foto.bmp`) ou remover o avatar agora remove também o arquivo antigo no volume de boot via `delete_from_boot_volume()`, impedindo que a animação antiga retorne após reiniciar.
14. **`ui/apps/app_forma.hpp`**: corrigida a colisão de IDs de controle (`C_LIGHT = 43`, `C_UNDO = 44`, fora do intervalo `C_TOOL..C_TOOL+2 = 40..42`) para que os botões de iluminação e desfazer executem seus comandos reais.
15. **`ui/shell.hpp`**: corrigida leitura fora dos limites em `reverse_search_history()` (`Ctrl+R`) após 25+ comandos, mapeando o índice no anel circular via `i % HIST` até `max(0, hist_count_ - HIST)`, e expandido `audit` com status real de `Cripto AES` e catálogo HTTPS.

---

## 4. Transparência sobre o que segue fora do escopo

- **Interpretador completo de ACPI AML (`_BST`/`_BIF`/`_BIX`) / EC I/O** para leitura dinâmica de bateria em notebooks sem `EFI_BATTERY_CHARGING_PROTOCOL`.
- **Testes em hardware físico real** (apenas Simulador ASan+UBSan, QEMU e GitHub Actions CI).
- **Isolamento de processos em Ring 3 / EL0, Wi-Fi/Bluetooth nativos e empacotamento PE32+ EFI de RISC-V 64**.

