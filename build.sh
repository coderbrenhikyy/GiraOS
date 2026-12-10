#!/usr/bin/env bash
# GiraOS Elite — compilacao cruzada (-Werror) para x86_64 e ARM64 + simulador.
#   ./build.sh          -> BOOTX64.EFI e BOOTAA64.EFI
#   ./build.sh test     -> tambem compila e roda o simulador/testes no hospedeiro
#   ./build.sh x86_64   -> SOMENTE BOOTX64.EFI (sem ARM64/ARMv7/RISC-V/QEMU/testes)
#   ./build.sh qemu     -> boot real no QEMU (x86_64 e ARM64) com teste de rede de ponta a ponta
set -euo pipefail
cd "$(dirname "$0")"

CXX="${CXX:-clang++}"
VER="$(sed -n 's/^#define GIRAOS_VERSAO "\(.*\)"/\1/p' include/versao.hpp)"
mkdir -p build/x86_64/EFI/BOOT build/arm64/EFI/BOOT build/armv7/EFI/BOOT build/riscv64

# v0.3 nao linkava: faltava -nostdlib (o lld-link procurava libcmt.lib).
# GIRAOS_BARE_METAL liga o codigo de entrada Ring 3/EL0 e de syscall
# (arch/x86_64/ring3_x86.hpp, arch/arm64/el0_arm64.hpp — P-RING3-1): sem
# ele, enter_ring3_iretq/enter_el0_eret/setup_syscall_msrs sao codigo morto
# em todos os builds. So afeta x86_64/ARM64 (os guardas checam a arch).
REPRO_FLAGS="-ffile-prefix-map=$PWD=."
COMMON_FLAGS="-std=c++20 -O2 -ffreestanding -fno-exceptions -fno-rtti -fno-threadsafe-statics \
  -DGIRAOS_BARE_METAL -fstack-protector-strong -mno-stack-arg-probe -fshort-wchar -fno-math-errno $REPRO_FLAGS -Wall -Wextra -Werror"
LINK_FLAGS="-nostdlib -fuse-ld=lld -Wl,-subsystem:efi_application -Wl,-entry:efi_main -Wl,/Brepro"
SOURCES_COMMON="boot/uefi_boot.cpp kernel/runtime.cpp kernel/main.cpp"

echo "=== [1/4] GiraOS Elite v$VER — x86_64 ==="
$CXX -target x86_64-unknown-windows -mno-red-zone -fcf-protection=full $COMMON_FLAGS $LINK_FLAGS \
    $SOURCES_COMMON arch/x86_64/hal_x86.cpp arch/x86_64/audio_x86.cpp arch/x86_64/kernel_x86.cpp \
    -o build/x86_64/EFI/BOOT/BOOTX64.EFI
if [[ "${1:-}" == "x86_64" ]]; then
    ls -l build/x86_64/EFI/BOOT/BOOTX64.EFI
    echo "=== Compilacao x86_64 concluida sem avisos (-Werror) ==="
    exit 0
fi

echo "=== [2/4] GiraOS Elite v$VER — ARM64 (AArch64) ==="
$CXX -target aarch64-unknown-windows -ffixed-x18 -mbranch-protection=standard -DGIRAOS_CACHE_ARM64_EL1 $COMMON_FLAGS $LINK_FLAGS \
    $SOURCES_COMMON arch/arm64/hal_arm64.cpp arch/arm64/kernel_arm64.cpp arch/arm64/audio_arm64.cpp \
    -o build/arm64/EFI/BOOT/BOOTAA64.EFI

echo "=== [3/4] GiraOS Elite v$VER — ARMv7-A (32 bits UEFI) ==="
$CXX -target thumbv7-unknown-windows-msvc $COMMON_FLAGS $LINK_FLAGS \
    $SOURCES_COMMON arch/armv7/hal_arm32.cpp -Wl,-entry:efi_main_arm32 \
    -o build/armv7/EFI/BOOT/BOOTARM.EFI
python3 -c 'import struct; p="build/armv7/EFI/BOOT/BOOTARM.EFI"; b=bytearray(open(p,"rb").read()); pe=struct.unpack_from("<I",b,0x3C)[0]; struct.pack_into("<H",b,pe+4,0x01C2); open(p,"wb").write(b)'

echo "=== [4/4] GiraOS Elite v$VER — RISC-V 64 (RV64GC ELF + binario bootavel OpenSBI) ==="
RV_FLAGS="-std=c++20 -O2 -mcmodel=medany -ffreestanding -fno-exceptions -fno-rtti -fno-threadsafe-statics -fstack-protector-strong -fshort-wchar -fno-math-errno -Wall -Wextra -Werror"
RV_OBJS=()
for f in $SOURCES_COMMON arch/riscv64/hal_riscv64.cpp; do
    obj="build/riscv64/$(basename "$f" .cpp).o"
    RV_OBJS+=("$obj")
    $CXX -target riscv64-unknown-elf -march=rv64gc -mabi=lp64d $RV_FLAGS -c "$f" -o "$obj" &
done
wait
if command -v ld.lld >/dev/null 2>&1; then
    ld.lld -T arch/riscv64/riscv64.ld --gc-sections -o build/riscv64/giraos_rv64.elf "${RV_OBJS[@]}"
    if command -v llvm-objcopy >/dev/null 2>&1; then
        llvm-objcopy -O binary build/riscv64/giraos_rv64.elf build/riscv64/giraos_rv64.bin
    fi
fi

ls -l build/x86_64/EFI/BOOT/BOOTX64.EFI build/arm64/EFI/BOOT/BOOTAA64.EFI build/armv7/EFI/BOOT/BOOTARM.EFI build/riscv64/hal_riscv64.o
# v2.6: instalador para Windows (um .exe com o carregador x86-64 embutido)
if command -v x86_64-w64-mingw32-g++ >/dev/null 2>&1; then
    bash ./tools/windows_setup/build.sh "$PWD/build/windows/GiraOS-Setup.exe"
else
    echo "(mingw-w64 ausente: GiraOS-Setup.exe nao gerado)"
fi
echo "=== Compilacao concluida sem avisos (-Werror) ==="

if [[ "${1:-}" == "qemu" ]]; then
    # Boot real das imagens UEFI no QEMU com virtio-net: DHCP, ping, DNS, HTTP,
    # HTTPS (TLS 1.3) e tentativa de Internet. Requer qemu-system-x86/arm e
    # OVMF/AAVMF, e as fixtures de ./build.sh test.
    for arch in x86_64 arm64; do
        echo "=== QEMU $arch: rede de ponta a ponta (modo nativo, driver virtio-net proprio) ==="
        python3 tests/qemu_net_test.py $arch
        echo "=== QEMU $arch: rede de ponta a ponta (modo firmware, SNP do UEFI) ==="
        python3 tests/qemu_net_test.py $arch --firmware
    done
    # v1.3: interrupcoes, preempcao, SMP (-smp 1/2/4), falhas isoladas, paginacao propria e panico
    echo "=== QEMU x86_64 e ARM64: nucleo preemptivo (interrupcoes, threads, SMP, falhas isoladas, panico) ==="
    python3 tests/qemu_kernel_test.py
    # v1.3: USB nativo (xHCI): escolha automatica do modo, teclado/tablet/mouse USB, UHCI e hub ficam no firmware
    echo "=== QEMU: acessibilidade (Narrador lendo da arvore a11y, so teclado) ==="
    python3 tests/qemu_a11y_test.py
    echo "=== QEMU: USB nativo (xHCI) em x86_64 e ARM64 ==="
    python3 tests/qemu_usb_test.py
    echo "=== QEMU: NVMe nativo em x86_64 e ARM64 (leitura, FAT, escrita com restauracao) ==="
    python3 tests/qemu_nvme_test.py
    if [[ -f tests/qemu_v14_test.py ]]; then
        echo "=== QEMU v1.4: Intel e1000, IPv6, auto-drivers HTTP+SHA256 e ARMv7 ==="
        python3 tests/qemu_v14_test.py
    fi
    exit 0
fi

if [[ "${1:-}" == "test" ]]; then
    echo "=== Fixtures reais (ffmpeg, clang/lld, python3, node, gcc) ==="
    FIX=build/fixtures
    if [[ ! -f $FIX/disk.lst || -n "$(find tests/make_fixtures.py tests/media_fixtures.py tests/repos tests/guests -newer $FIX/disk.lst -print -quit)" ]]; then
        rm -rf $FIX
        python3 tests/make_fixtures.py $FIX
    fi
    if [[ ! -f $FIX/v19/tv.info || tests/v19_fixtures.py -nt $FIX/v19/tv.info ]]; then python3 tests/v19_fixtures.py $FIX; fi
    echo "=== Simulador hospedeiro + testes (ASan + UBSan) ==="
    mkdir -p build/host build/screens build/forge
    HOST_CXX="${HOST_CXX:-g++}"   # g++ traz o runtime do ASan/UBSan na maioria das distros
    $HOST_CXX -std=c++20 -O1 -g -fno-exceptions -fno-rtti -fno-math-errno -Wall -Wextra -Werror \
        -fsanitize=address,undefined -fno-sanitize-recover=undefined \
        kernel/main.cpp arch/host/hal_host.cpp tests/host_sim.cpp tests/sock_bridge.cpp -o build/host/giraos_sim
    echo "=== Servidor TLS de teste (Python ssl / OpenSSL) ==="
    rm -f $FIX/tls/portas.txt
    python3 tests/tls_server.py $FIX/tls &
    TLS_PID=$!
    trap 'kill $TLS_PID 2>/dev/null || true' EXIT
    for _ in $(seq 100); do [[ -f $FIX/tls/portas.txt ]] && break; sleep 0.1; done
    ./build/host/giraos_sim unit $FIX
    echo "=== Auditoria do instalador e FAT32 (23 cenarios, ASan + UBSan) ==="
    $HOST_CXX -std=c++20 -O1 -g -fno-exceptions -fno-rtti -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=undefined tests/installer_audit.cpp tests/audit_bridge.cpp arch/host/hal_host.cpp tests/sock_bridge.cpp -o build/host/installer_audit
    mkdir -p audit_out && ./build/host/installer_audit
    echo "=== Execucao NATIVA dos ELF x86_64 gerados pelo GiraForge CC ==="
    for app in c_app c_torture conta_cpp; do
        set +e
        ./build/forge/$app.x64.elf > build/forge/$app.native.out
        rc=$?
        set -e
        if ! cmp -s build/forge/$app.native.out $FIX/ref/repo_$app.out || [[ "$rc" != "$(cat $FIX/ref/repo_$app.rc)" ]]; then
            echo "  [FALHA] $app: saida nativa difere do gcc/g++"; exit 1
        fi
        echo "  [OK] $app: saida e codigo de saida ($rc) identicos ao gcc/g++"
    done
    ./build/host/giraos_sim scenario build/screens 640 480 640 1 $FIX
    ./build/host/giraos_sim scenario build/screens 1366 768 1376 0 $FIX
    ./build/host/giraos_sim scenario build/screens 1920 1080 1920 1 $FIX
    ./build/host/giraos_sim scenario build/screens 3840 2160 3840 1 $FIX
    echo "=== Vitrine (todos os apps, inclusive Navegador com HTTPS, abas e favoritos) ==="
    mkdir -p build/vitrine
    ./build/host/giraos_sim showcase build/vitrine 1280 720 $FIX
    echo "=== Acessibilidade v4.5: 100% teclado, arvore a11y + Narrador, escala, preferencias, toast, Wi-Fi/BT ==="
    mkdir -p build/a11y
    for res in "640 480" "1280 720" "1366 768" "1920 1080" "2560 1440"; do
        ./build/host/giraos_sim a11y build/a11y $res $FIX
    done
    echo "=== Arquivos exportados conferidos por decodificadores independentes (Pillow, wave, ffmpeg) ==="
    python3 tests/check_exports.py build/vitrine/lume_exportado.jpg build/vitrine/lume_exportado.png build/vitrine/estudio_exportado.wav \
        --revela build/vitrine/revela_exportado.mp4 build/vitrine/revela_exportado.yuv build/vitrine/revela_trilha.wav \
        --gif build/vitrine/v14_perfil_video.gif
    echo "=== Todos os testes aprovados ==="
fi

