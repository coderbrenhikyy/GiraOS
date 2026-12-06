# DECISAO-WIFI-ATH9K-HTC — Escolha da família Wi-Fi (GiraOS v2.2)

Data: 2026-12-06. Frente DRIVERS.

## Decisão
**Uma família: ath9k_htc, chip AR9271 (USB, VID:PID 0x0CF3:0x9271),
802.11n 2,4 GHz 1x1, firmware `ath9k_htc/htc_9271-1.4.0.fw`.**

## Por que ath9k_htc (e não as outras)

| família | transporte | firmware | por que não |
|---|---|---|---|
| **ath9k_htc (AR9271)** | USB bulk | redistribuível, aberto | **escolhida** |
| iwlwifi (Intel AX210 etc.) | PCIe + MSI-X | ucode proprietário grande | PCIe/MSI-X + maquinaria 802.11ax completa; ucode fechado e volumoso |
| rtw88 / rtw89 (Realtek) | PCIe/USB | firmware proprietário | driver maior, menos documentado para host |
| mt76 (MediaTek) | PCIe/USB | firmware proprietário | idem; mais variantes de chip |

Critérios que decidiram:
1. **Firmware redistribuível e aberto.** O firmware do AR9271 é
   distribuído no linux-firmware (`ath9k_htc/htc_9271-1.4.0.fw`)
   sob as licenças `LICENCE.atheros_firmware` e
   `LICENCE.open-ath9k-htc-firmware` (projeto
   open-ath9k-htc-firmware) — firmware aberto, redistribuível sem
   acordo com o fabricante. O iwlwifi exige ucode proprietário da
   Intel, grande e com mais restrições.
2. **Soft-MAC.** O ath9k_htc é soft-MAC: o host faz o MLME 802.11
   (autenticação, associação, varredura) e o firmware só faz o
   resto. O GiraOS já tem MLME em `net/wifi_assoc.hpp` — o driver
   novo reaproveita isso em vez de reimplementar uma máquina de
   estados 802.11ax.
3. **Transporte mais simples que o GiraOS pode falar.** USB bulk
   (o xHCI já existe; falta só bulk — o mesmo trabalho que o
   Bluetooth USB precisa). PCIe + MSI-X do iwlwifi é um salto
   maior de infraestrutura.
4. **Um chip, não uma família de chips.** AR9271 é um único chip
   bem documentado, com o firmware v1.4.0 estável há anos. O
   escopo é deliberadamente estreito: um driver-esqueleto correto
   para um chip vale mais que três drivers incompletos.

## Limite honesto
802.11n 1x1 (até ~150 Mbps teóricos), 2,4 GHz apenas. **Não é
Wi-Fi 6.** iwlwifi daria Wi-Fi 6E, mas ao custo de todo o resto
acima. Se o GiraOS precisar de Wi-Fi 6 depois, o caminho é outro
driver — este não vira iwlwifi por evolução incremental.

## Protocolo (verificado contra fontes do kernel Linux, 2026-12-06)
- `htc_hst.h`: quadro HTC de 8 bytes (endpoint_id, flags,
  `payload_len` BE16, control[4]); mensagem HTC Ready
  (message_id/credits/credit_size BE16, max_endpoints).
- `ath9k/wmi.h`: `wmi_cmd_hdr` (command_id BE16, seq_no BE16);
  IDs ECHO 0x0001, GET_FW_VERSION 0x0003, ATH_INIT 0x0006,
  START_RECV 0x000C, evento TGT_RDY 0x1001.
- Tag de TX USB: 0x697e (`ATH_USB_TX_STREAM_MODE_TAG`).
- Download do firmware em blocos EP0 de 512 bytes; o dispositivo
  **re-enumera** depois do download (some e volta) — a enumeração
  USB precisa tratar isso.
- Tamanho do firmware v1.4.0: ~51.008 bytes segundo um projeto de
  engenharia reversa de terceiros — **indicativo apenas**; o driver
  não depende desse tamanho (só dos limites de `fwverify`).

## Firmware e verificação
- O blob vai em `/disco/firmware/ath9k_htc/htc_9271-1.4.0.fw` e o
  SHA-256 dele no manifesto `/disco/firmware/manifest.txt`.
- A verificação usa `net/fw_verify.hpp` (`fwverify::verify`) com
  **SHA-256 fixado do manifesto**; sem fixação o driver recusa
  (UNPINNED), com divergência recusa (HASH_MISMATCH).
- **O hash SHA-256 do blob real NÃO está embutido em nenhum
  arquivo desta frente** — ninguém mediu o blob real aqui. O
  operador deve fixá-lo com `sha256sum` de uma cópia confiável do
  linux-firmware (procedimento em `INTEGRACAO-DRIVERS-v2.2.md`,
  §3). Os testes fixam o hash do blob **falso**, provando o fluxo
  sem inventar o hash real.
- A checagem de sanidade do blob é só por limites de tamanho
  (`fwverify`); não há magic verificado — documentado como limite.

## O que foi implementado e o que falta
- Implementado: detecção por VID:PID, verificação de firmware com
  hash fixado, download em blocos de 512, handshake HTC/WMI
  (Ready → ECHO → versão → TGT_RDY), parse de beacon/probe-response
  (SSID, canal, RSN/WPA), builders de Authentication/Association
  Request, quadros de dados EAPOL via `wifiassoc::RadioBackend`,
  estados DETECTED → … → READY → SCANNING/ASSOCIATING/ASSOCIATED/
  FAILED. Tudo testado no simulador com `FakeHtcUsb` (ver
  `RELATORIO-DRIVERS-v2.2.md`, §2.1).
- **NÃO TESTADO** (só validável em hardware/QEMU): datapath 802.11
  real (TX/RX de RF, calibração, tabelas de taxa, AMPDU, roaming),
  associação real contra um AP, download real do firmware com
  re-enumeração USB. O RSSI fica em -100/desconhecido (o layout do
  cabeçalho de status RX não foi implementado — nunca inventado).
