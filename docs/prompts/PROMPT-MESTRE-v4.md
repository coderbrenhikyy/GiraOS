# PROMPT MESTRE — ATUALIZAÇÃO MAJOR GIRAOS ELITE (HARDWARE REAL, DRIVERS, ENERGIA, INSTALADOR >4GB E UI/UX HIGH-END)

> Texto do dono, mantido como enviado. Antes de executar, leia `docs/GAP-PROMPT-MESTRE.md` (estado real e conflitos).

## 1. PAPEL E DIRETRIZ DE EXECUÇÃO
Atue como uma equipe de engenharia de sistemas operacionais de nível sênior (Kernel, Drivers, Firmware/ACPI, Storage e UI/UX Compositor). Você vai executar uma **atualização massiva e definitiva no GiraOS Elite**, elevando-o ao padrão de acabamento, estabilidade e fluidez de sistemas high-end (**macOS, Windows 11, iPadOS, One UI, Linux e Android**).

- **Orquestração Paralela:** Utilize **subagentes especializados** em paralelo (1: Auditoria & Core Kernel; 2: Energia, ACPI/EC & Bateria Dell; 3: Drivers GPU, Rede, Bluetooth & USB; 4: Instalador >4GB & Persistência Storage; 5: UI/UX & Compositor; 6: QA Automatizado em QEMU e Renode).
- **Zero Pontas Soltas:** Audite o repositório **linha por linha, arquivo por arquivo**. Elimine qualquer botão morto, menu decorativo, stub incompleto, código legado desatualizado, memory leak ou race condition. Tudo na interface deve ser 100% real e funcional.

## 2. HARDWARE ALVO REAL & COMPATIBILIDADE AMPLA
Garanta suporte nativo e otimizado tanto para hardware genérico (x86_64 UEFI/BIOS e ARMv8/ARMv9) quanto especificamente para a máquina de validação física:
- **Máquina:** Dell Inspiron 5558 (BIOS A18, GPT, Secure Boot desativado)
- **CPU:** Intel Core i3-5005U (Broadwell)
- **GPU Integrada:** Intel HD Graphics 5500 (Broadwell GT2)
- **Wireless & Bluetooth:** Qualcomm Atheros QCA9565 (AR9565 PCIe Wi-Fi + USB Bluetooth)
- **Ethernet:** Realtek PCIe FE/GbE (RTL810xE / RTL8168)
- **Armazenamento:** SSD SATA/NVMe em tabela GPT (ex.: Patriot Burst / Kingston SA400)

## 3. ENGENHARIA DE ENERGIA & CARREGAMENTO FORÇADO SEGURO (DELL INSPIRON 5558)
O notebook está com bateria em 0% e bloqueio de carregamento por falha no reconhecimento do carregador (protocolo 1-Wire `PS_ID` da Dell). Implemente nativamente no kernel/subsistema ACPI do GiraOS um **Módulo de Controle de Energia e Carga Segura** para que o sistema **já inicialize carregando a bateria com segurança**, mesmo que leve várias horas:

1. **Desbloqueio de Throttling e EC (Embedded Controller):**
   - Limpe o bit `BD PROCHOT` no registrador `MSR 0x1FC` (`MSR_POWER_CTL`) no boot para impedir que a CPU fique travada em clock mínimo.
   - Implemente comunicação direta com as portas do ACPI EC (`0x62` / `0x66`) e com o controlador **Intel Broadwell SMBus (`PCI 00:1f.3`)**.
2. **Injeção/Emulação Segura de Comando de Carga (SMBus Charger IC):**
   - Comunique-se diretamente via SMBus/I2C com o CI carregador (BQ24735 / ISL88731, endereço `0x09`) e a Smart Battery (`0x0B`), contornando a trava de identificação do pino central do carregador Dell.
   - Escreva os registradores `ChargeVoltage()` (`0x15`) e `ChargeCurrent()` (`0x14`) com watchdog periódico (a cada 1–2 segundos) para manter o circuito de carga ativo continuamente.
3. **Máquina de Estados de Carga Lenta Segura (*Safe Trickle-to-Nominal*):**
   - **Estágio 1 (Recuperação 0%–5%):** Inicie com corrente ultra-conservadora (`250 mA` a `500 mA`) para reativar células profundamente descarregadas sem estresse térmico.
   - **Estágio 2 (Carga Lenta Contínua):** Escale gradualmente para `750 mA`–`1200 mA` apenas se a temperatura da bateria (`SMBus 0x08`) estiver abaixo de `40°C` e a tensão subir de forma estável.
   - **Proteção Térmica e Sobretensão:** Corte ou reduza imediatamente a corrente caso detecte anomalia térmica, variação brusca de tensão ou desconexão da fonte.
4. **Indicador Real de Bateria:**
   - Leia `RelativeStateOfCharge` (`0x0D`), `RemainingCapacity` (`0x0F`), `FullChargeCapacity` (`0x10`), `Voltage` (`0x09`) e `Current` (`0x0A`) diretamente via SMBus/ACPI para exibir na barra do sistema a **porcentagem verdadeira**, status real (`Carregando - Modo Seguro`, `Carregado`, `Na Bateria`), potência em Watts (W) e tempo estimado.

## 4. QUEBRA DA LIMITAÇÃO DE 4 GB DO INSTALADOR & PERSISTÊNCIA SILENCIOSA
1. **Eliminar o Teto de 4 GB do Instalador:**
   - Audite o instalador visual/animado e o empacotador de imagem para eliminar qualquer limitação de 4 GB (causada pelo limite de arquivo único `4 GiB - 1` do FAT32 na partição EFI ou por variáveis inteiras de 32 bits `uint32_t` em offsets/tamanhos).
   - Migre todos os ponteiros de disco, descritores DMA, buffers de descompressão e endereçamento LBA para **64 bits (`uint64_t` / LBA48)**.
   - Implemente streaming direto para partições GPT nativas (ou divisão automática em chunks `< 2 GB` + suporte a exFAT/sistema de arquivos nativo), permitindo instalar sistemas de 8 GB, 16 GB, 32 GB+ diretamente no SSD/NVMe sem depender de pendrive.
2. **Gravação Automática e Silenciosa (Estilo macOS / Windows):**
   - Monte o sistema de arquivos principal e diretórios de usuário em modo leitura/escrita (`RW`) persistente por padrão no SSD, HDD ou NVMe.
   - **Nunca peça permissão ou confirmação ao usuário para salvar arquivos, configurações, redes Wi-Fi, pareamentos Bluetooth ou estado do sistema.** Implemente journaling / write-back cache seguro com flush automático em segundo plano.

## 5. DRIVERS NATIVOS, PORTABILIDADE DE HARDWARE & CONECTIVIDADE TOTAL
Escreva ou porte drivers nativos completos e estáveis para o GiraOS:
1. **Gráficos Integrados Intel (Intel HD Graphics 5500 / Broadwell e gerações próximas):**
   - Driver nativo de modesetting (KMS/DRM próprio), framebuffer linear de alta resolução em **60 Hz+ nativos**, cursor por hardware, aceleração 2D/blitting/composição e suporte a saída interna (eDP/LVDS) e externa (HDMI).
2. **Wi-Fi e Bluetooth Nativos (Qualcomm Atheros QCA9565 + Genéricos):**
   - Portar/implementar driver PCIe para **Qualcomm Atheros QCA9565 (`ath9k`)** com suporte completo a WPA2/WPA3, scan ativo/passivo e reconexão automática.
   - Implementar pilha Bluetooth completa (USB HCI para **Atheros AR3012/QCA9565**, L2CAP, RFCOMM, HID e PAN) com firmware loader integrado.
3. **USB Universal (`xHCI` / `EHCI`) & Gerenciamento de Celulares:**
   - Reconhecimento plug-and-play de **pendrives, SSDs/HDDs externos (USB Mass Storage BOT e UASP)** com montagem automática no gerenciador de arquivos.
   - Suporte a **controles/gamepads** (USB HID e XInput).
   - Suporte nativo a **smartphones Android e iOS via protocolos MTP e PTP**: permitir abrir, visualizar, editar, copiar, mover e excluir fotos, vídeos e arquivos internos do celular diretamente no Gerenciador de Arquivos do GiraOS (como um Windows Explorer aprimorado e mais rápido).
4. **Ancoragem de Internet (USB Tethering & Bluetooth Tethering):**
   - Implementar drivers de rede USB **`RNDIS`, `CDC-ECM` e `CDC-NCM`** para compartilhar internet do celular via cabo USB instantaneamente.
   - Implementar perfil **`BNEP` (Bluetooth Personal Area Network)** para receber internet via ancoragem Bluetooth, integrando ambos ao cliente DHCP/DNS/IPv4/IPv6 do sistema.

## 6. UI/UX HIGH-END MINIMALISTA & FUNCIONAL
Refine completamente a interface gráfica seguindo uma estética **minimalista, limpa, responsiva e de nível sênior** (sem poluição visual, com tipografia nítida, animações fluidas a 60 FPS e zero elementos falsos):
- **Flyout de Wi-Fi (ao clicar no ícone da barra):**
  - Botão funcional para **Ligar / Desligar** o adaptador Wi-Fi.
  - Lista em tempo real das **redes Wi-Fi disponíveis** (com intensidade de sinal e cadeado de segurança) e seção separada para **redes já salvas** (com opção de conectar, esquecer e conectar automaticamente).
  - Modal limpo para digitar senha e conectar sem travar a UI.
- **Flyout de Bluetooth (ao clicar no ícone da barra):**
  - Botão funcional para **Ligar / Desligar** o Bluetooth.
  - Lista de **dispositivos salvos/pareados** (celulares, fones, controles) e varredura em tempo real de **dispositivos próximos disponíveis** com pareamento em um clique e opção de ativar **Internet via Bluetooth (PAN)**.
- **Gerenciador de Arquivos Unificado:**
  - Barra lateral inteligente exibindo Disco Interno (SSD/NVMe), Unidades USB Externas, Smartphones Conectados (MTP/PTP) e integração com **GiraDrop, GiraSync e GiraContínuo**.

## 7. VALIDAÇÃO RIGOROSA (QEMU, RENODE & SANITIZERS)
Antes de encerrar, valide toda a atualização:
1. Compile e execute a suíte de testes com **ASan + UBSan** ativados (zero memory leaks, zero buffer overflows, zero undefined behavior).
2. Teste o boot completo, o instalador com uma imagem **maior que 6 GB** em disco virtual GPT/NVMe, a persistência automática, o gerenciador de arquivos, o tethering e os flyouts de Wi-Fi/Bluetooth no **QEMU** (x86_64 UEFI e Legacy BIOS) e periféricos ARM no **Renode**.
3. Entregue ao final um relatório técnico objetivo listando os arquivos modificados/criados, os testes aprovados e o estado de cada subsistema.
