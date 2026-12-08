#!/bin/sh
# Disco GPT "estilo Windows 10/11" para testar o dual boot no QEMU:
#   1 ESP FAT32 100 MiB (\EFI\Microsoft\Boot\bootmgfw.efi + \EFI\Boot\bootx64.efi)
#   2 MSR 16 MiB   3 "Windows" NTFS (simulado) 1 GiB   resto: espaco nao alocado (~2,9 GiB)
set -e
IMG=${1:-windows.img}; DIR=$(dirname "$0")
rm -f "$IMG"; truncate -s 4G "$IMG"
sgdisk -o -n1:2048:+100M -t1:EF00 -c1:"EFI system partition" \
          -n2:0:+16M -t2:0C01 -c2:"Microsoft reserved partition" \
          -n3:0:+1G -t3:0700 -c3:"Basic data partition" "$IMG" >/dev/null
OFF=$((2048*512))
mformat -i "$IMG@@$OFF" -F -c 1 -v SYSTEM -T $((100*2048)) -h 64 -s 32 ::
mmd -i "$IMG@@$OFF" ::/EFI ::/EFI/Microsoft ::/EFI/Microsoft/Boot ::/EFI/Boot
mcopy -i "$IMG@@$OFF" "$DIR/bootmgfw.efi" ::/EFI/Microsoft/Boot/bootmgfw.efi
mcopy -i "$IMG@@$OFF" "$DIR/bootmgfw.efi" ::/EFI/Boot/bootx64.efi
S3=$(sgdisk -i3 "$IMG" | awk '/First sector/{print $3}')
printf '\353\122\220NTFS    ' | dd of="$IMG" bs=512 seek="$S3" conv=notrunc status=none
sgdisk -p "$IMG"
