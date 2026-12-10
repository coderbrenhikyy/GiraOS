#!/usr/bin/env bash
# Teste ao vivo da NIC USB (ancoragem RNDIS): sobe o GiraOS no QEMU SEM placa de rede, pluga um usb-net depois do boot e confere
# enumeracao, handshake RNDIS e DHCP; depois remove. Uso: bash tools/live/usbnic_test.sh   (precisa do EFI x86_64 em build/)
cd "$(dirname "$0")/../.." || exit 2
G="python3 tools/live/giralive.py"
$G stop >/dev/null 2>&1; sleep 1
$G start --arch x86_64 >/dev/null 2>&1 || { echo "FALHA: nao subiu"; exit 2; }
sleep 45
$G hmp "netdev_add user,id=hpn1" >/dev/null 2>&1
$G hmp "device_add usb-net,netdev=hpn1,id=hp1" >/dev/null 2>&1
sleep 20
$G grep "xHCI porta" 2>&1 | tail -8
$G grep "Rede:" 2>&1 | tail -3
ok=1
# o giralive grep sai com 0 mesmo sem achar nada: testa a SAIDA
tem() { [ -n "$($G grep "$1" 2>/dev/null)" ]; }
tem "ancoragem USB (RNDIS) pronta" || { echo "FALHA: handshake RNDIS nao concluiu"; ok=0; }
tem "ancoragem USB ativa" || { echo "FALHA: a pilha nao trocou para a NIC USB"; ok=0; }
$G hmp "device_del hp1" >/dev/null 2>&1; sleep 6
tem "ancoragem USB removida" || { echo "FALHA: remocao nao registrada"; ok=0; }
$G stop >/dev/null 2>&1
[ $ok = 1 ] && echo "PASS: NIC USB RNDIS enumerada, ativa e removida" || exit 1
