---
name: gate-de-seguranca-fisica
description: Gate obrigatorio para mudancas em carga de bateria, EC/SMBus, escrita em disco e bootloader, exigindo checklist fail-safe contra datasheet e aprovacao humana.
---
# Gate de Seguranca Fisica (R2 Critico)

**Escopo:** `arch/dell_safe_charge.hpp`, `arch/ec_charge.hpp`, `arch/acpi_ec.hpp`, `kernel/installer*.hpp`, `boot/uefi_boot.cpp`.

1. **Checklist Fail-Safe Obrigatorio:**
   - Leitura de sensor/SMBus invalida = abortar/inibir imediatamente (`CURRENT=0`, `INHIBIT=1` com read-back).
   - Watchdog hardware (`WDTMR_ADJ`) verificado por read-back antes de liberar corrente.
   - Limites de tensao derivados do pack real (3S <= 13050 mV; 4S <= 17400 mV) e `SBS_BATTERY_STATUS (0x16)` monitorado em todo ciclo.
   - `BD PROCHOT` (`MSR_POWER_CTL`) restaurado em `stop()` e `emergency_cutoff()`.
   - Instalador bloqueia gravacao sobre `boot_block_idx` e oferece `dry_run`.
2. **Validacao em Host:** 100% dos caminhos de falha cobertos por testes unitarios ASan+UBSan.
3. **Barreira Humana:** marcar **sempre** como `PENDENTE DE APROVACAO HUMANA / VALIDACAO EM HARDWARE` ate execucao supervisionada em bancada com log real fornecido pelo dono.
