---
name: revisao-por-modo
description: Revisao estruturada em modos distintos (produto, arquitetura, paranoico, seguranca/CSO, QA, design, retro) com travas careful/freeze/guard para areas R2.
---
# Revisao por Modo (GiraOS)

1. Classifique a mudanca por risco: `R0` (docs/testes/codigo morto), `R1` (logica comum), `R2` (cripto, parsers, memoria, disco, bootloader, bateria/EC).
2. Para `R1`/`R2`, execute revisao em modos separados:
   - **Arquitetura:** acoplamento, alocacao freestanding, reentrancia/IRQ.
   - **Paranoico/CSO:** overflows, UAF, race conditions, fail-closed, superficie DMA/MMIO.
   - **QA:** teste RED->GREEN, casos de borda, cobertura de erro.
3. Em areas `R2` fisicas (`arch/dell_safe_charge.hpp`, `kernel/installer.hpp`, `boot/uefi_boot.cpp`), ative trava `guard`: exija checklist de falha segura e **aprovacao humana explicita** antes de marcar concluido.
