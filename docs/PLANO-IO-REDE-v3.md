# GiraOS Elite — Plano de I/O Assíncrono e Rede de Produção (T-31)

## 1. Estado Atual (v2.4)
- **AHCI (T-10):** BOHC handoff, `CAP.S64A`, lock por porta, multi-slot `PxCI`, MSI e timeout TSC implementados em `arch/ahci.hpp`.
- **NVMe (T-11):** `memcpy`, lock de fila e submissão em lote `QD > 1` (`submit_batch`) implementados em `arch/nvme.hpp`.
- **Rede (T-22):** `tls_proxy.hpp` endurecido; `net/ipv4_reasm.hpp` com remontagem IPv4 (anti-sobreposição + timeout) e `TcpServerListener` com SYN cookies HMAC-SHA256 e `TIME_WAIT`.
- **Bluetooth (`arch/btusb.hpp`) e Wi-Fi (`net/wifi_ath9k_htc.hpp`):** **CONGELADOS** (§4) até implementação de transporte xHCI bulk + isócrono real.

## 2. Roteiro T-31 (Pré-requisitos para Descongelar BT/Wi-Fi)
1. **xHCI orientado a eventos (MSI/MSI-X):** substituir polling por anel de eventos com dispatch por `slot_id`/`ep_id`; implementar endpoints **Bulk IN/OUT** e **Isochronous** reais (removendo loopback de `XhciBtOps`).
2. **NVMe multi-fila por CPU:** 1 par SQ/CQ por núcleo online + MSI-X por fila.
3. **e1000 / VirtIO-Net NAPI-like:** mitigação de interrupção com budget de pacotes por tick.
4. **Wi-Fi WPA3-SAE + PMF (802.11w):** somente após datapath real `ath9k_htc` sobre xHCI bulk.
5. **Bluetooth:** pilha BLE (GATT/ATT/L2CAP) antes de HFP/SCO, com chaves armazenadas via `data_at_rest::seal_key_aead` (T-21).
