# Quadro de agentes — v4.7 Wi-Fi/Bluetooth nativo no Dell Inspiron 15 5558

Integrador único: sessão principal (Claude). Subagentes Haiku 5.5 trabalham só em leitura e devolvem relatório;
toda escrita na árvore é feita pelo integrador. Sem git neste ambiente: a "branch" é a própria árvore, com
backup do que o pacote 4.7.0 sobrescreveu em `scratchpad/v47/bak/`.

| Card | Dono | Estado | Evidência | Portão para avançar |
|---|---|---|---|---|
| W1 Tabelas reais AR9565 (ath9k, ISC) | integrador | **Merged** | `make ar9565-initvals-check` em dia; 711 registros gravados no simulador | regressão completa verde |
| W2 Sequência `ar9003_hw_process_ini` | integrador (+Haiku extração) | **Merged** | `qca9565_radio_test` 37/0 | regressão completa verde |
| W3 Sintetizador 2,4 GHz (`ar9003_hw_set_channel`) | integrador | **Merged** | chansel ch1/ch11 = fórmula do ath9k | regressão completa verde |
| W4 PLL BB DPLL (`ath9k_hw_init_pll`, 9565) | integrador | **Merged** | teste dos campos DPLL1/2 | regressão completa verde |
| W5 Auditoria `regs.hpp` | Haiku (auditoria) → integrador | **Merged** | 17 endereços corrigidos, 10 escritas inventadas removidas | regressão completa verde |
| W6 Calibração (`ar9003_calib.c`) | — | Backlog | — | port + teste contra o ath9k |
| W7 Potência TX da EEPROM (`ar9003_eeprom.c`) | — | Backlog | — | port + teste com imagem OTP real |
| W8 Espúrio (`ar9003_hw_spur_mitigate`) | — | Backlog | — | port + teste |
| W9 Erro fatal via `AR_INTR_SYNC_CAUSE` | — | Backlog | shortcut marcado em `radio.hpp` | port + teste |
| W10 Chamar o rádio no boot (BAR real, `init_pci`) | integrador | **Merged** | `arch/qca9565_native.hpp` no boot x86_64; QEMU 7/0 sem a placa | — |
| B1 Carregador ath3k | integrador | **Merged** | `ath3k_fw_test` 16/0 | regressão completa verde |
| B2 Bluetooth nativo no boot/UI (`arch/bt_native.hpp`) | integrador | **Merged** | `bt_native_test` 8/0; lint freestanding | regressão completa verde |
| T1 Teste "Gerar PIN" | Haiku (diagnóstico) → integrador | **Merged** | AP simulado segura o M1; a11y 107/0 | — |
| L1 Caixa-preta 4.7.1 (merge 3 vias + correção de privacidade) | integrador | **Merged** | `test-flight-log` 47/0; texto digitado não vai ao log | — |
| H1 Validação no notebook (runbook 80) | **usuário** | **Blocked** | — | firmware `ar3k/` em `/disco/firmware` + roteador real |

Regressão completa (2026-12-09): a11y 107/0, unit 3537/0, 4 arquiteturas sem avisos, QEMU x86_64 7/0, hw-sim 16+32+37+8, caixa-preta 47/0.
Próximas sessões, nesta ordem: W7, W6, W8, W9. H1 só o usuário destrava.
Candidato a skill compartilhada: "portar tabela de fabricante com gerador + checagem `cmp`" (W1), reutilizável
para o RTL8106E e outros chips.
