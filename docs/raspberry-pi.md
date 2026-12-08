# GiraOS no Raspberry Pi (cartão SD)

> Estado: a imagem é gerada e verificada por software (releitura + SHA-256 + driver FAT do próprio
> GiraOS). **Nenhum Raspberry Pi físico foi testado.**

O Pi não tem UEFI de fábrica. O GiraOS usa o firmware UEFI da comunidade (projeto pftf):
RPi 4: <https://github.com/pftf/RPi4/releases> · RPi 3: <https://github.com/pftf/RPi3/releases>.
Esses arquivos têm licença própria e não são distribuídos com o GiraOS.

1. `./build.sh` (gera `build/arm64/EFI/BOOT/BOOTAA64.EFI`).
2. Baixe e descompacte o .zip do pftf numa pasta, por exemplo `fw/`.
3. `python3 tools/make_sd_image.py --firmware fw --out giraos-rpi.img` (padrão 64 MiB; `--size-mb` muda).
4. Confira: `python3 tools/make_sd_image.py --verify giraos-rpi.img`.
5. Grave — **confira o dispositivo, o conteúdo dele é apagado**:
   - Linux/macOS: `sudo dd if=giraos-rpi.img of=/dev/sdX bs=4M conv=fsync`
   - Windows: Raspberry Pi Imager → "Use custom" ou balenaEtcher.
6. Ligue o Pi com HDMI e teclado USB. O firmware UEFI carrega `EFI/BOOT/BOOTAA64.EFI`.

`giraos.cfg` sai com `modo=firmware` (teclado, mouse, controles e toque pelo USB do firmware).
No UEFI do Pi 4, o limite de 3 GiB de RAM vem ligado; desative em *Device Manager → Raspberry Pi
Configuration → Advanced* se quiser usar toda a memória.

**v1.3.** No `modo=firmware` o núcleo continua cooperativo (o UEFI é dono das interrupções e do USB), que
é o caminho recomendado no Pi. `modo=nativo` liga o núcleo preemptivo do ARM64 (GIC pela MADT, timer pela
GTDT, outros núcleos por PSCI) e os drivers próprios (xHCI, NVMe), mas **nada disso foi testado num Pi**:
só no QEMU `virt`. O Pi 4 tem GIC-400 (GICv2) e o USB atrás do chip VL805 em PCIe, que o driver xHCI nunca viu.

