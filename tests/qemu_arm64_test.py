#!/usr/bin/env python3
"""GiraOS Elite v2.0 — Verificacao de boot ARM64 no QEMU (virt + cortex-a72 + AAVMF).
Procura automaticamente o firmware UEFI ARM64 (AAVMF_CODE.fd / QEMU_EFI.fd),
monta uma imagem ESP FAT com EFI/BOOT/BOOTAA64.EFI e verifica a saida serial.
"""
import os, shutil, subprocess, sys, tempfile

AAVMF_CANDIDATES = [
    "/usr/share/AAVMF/AAVMF_CODE.fd",
    "/usr/share/AAVMF/AAVMF_CODE.no-secboot.fd",
    "/usr/share/qemu-efi-aarch64/QEMU_EFI.fd",
    "/usr/share/edk2/aarch64/QEMU_EFI.fd",
    "/usr/share/edk2-armvirt/aarch64/QEMU_EFI.fd",
]

def find_firmware():
    env = os.environ.get("AAVMF_CODE")
    if env and os.path.isfile(env):
        return env
    for p in AAVMF_CANDIDATES:
        if os.path.isfile(p):
            return p
    return None

def main():
    efi = sys.argv[1] if len(sys.argv) > 1 else "build/arm64/EFI/BOOT/BOOTAA64.EFI"
    timeout_s = int(sys.argv[2]) if len(sys.argv) > 2 else 45
    if not os.path.isfile(efi):
        print(f"[ERRO] {efi} nao encontrado. Compile com 'bash build.sh' primeiro.")
        return 2
    qemu = shutil.which("qemu-system-aarch64")
    if not qemu:
        print("[SKIP] qemu-system-aarch64 ausente neste ambiente.")
        return 0
    fw = find_firmware()
    if not fw:
        print("[SKIP] Firmware UEFI ARM64 (AAVMF/QEMU_EFI.fd) ausente.")
        return 0

    with tempfile.TemporaryDirectory() as tmp:
        esp = os.path.join(tmp, "esp")
        os.makedirs(os.path.join(esp, "EFI", "BOOT"), exist_ok=True)
        shutil.copy2(efi, os.path.join(esp, "EFI", "BOOT", "BOOTAA64.EFI"))
        with open(os.path.join(esp, "giraos.cfg"), "w") as f:
            f.write("autoteste=arm64\n")
        cmd = [
            qemu,
            "-machine", "virt,gic-version=3",
            "-cpu", "cortex-a72",
            "-m", "512M",
            "-smp", "2",
            "-bios", fw,
            "-drive", f"file=fat:rw:{esp},format=raw,if=virtio",
            "-device", "ramfb",
            "-nographic",
            "-serial", "mon:stdio",
            "-no-reboot",
        ]
        print("Executando:", " ".join(cmd))
        try:
            p = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=timeout_s, text=True, errors="replace")
            out = p.stdout
        except subprocess.TimeoutExpired as e:
            out = (e.stdout.decode("utf-8", errors="replace") if isinstance(e.stdout, bytes) else (e.stdout or ""))
        ok_uefi = ("UEFI" in out) or ("BdsDxe" in out) or ("GiraOS" in out)
        ok_kernel = ("GiraOS" in out) or ("ARM64" in out)
        print(f"Saida serial: {len(out)} bytes | UEFI={ok_uefi} | Kernel={ok_kernel}")
        if out:
            print(out[-1200:])
        if ok_kernel:
            print("[OK] Boot ARM64 verificado no QEMU.")
            return 0
        print("[AVISO] Firmware UEFI respondeu, mas kernel ARM64 nao imprimiu banner dentro do tempo limite.")
        return 1 if ok_uefi else 2

if __name__ == "__main__":
    sys.exit(main())

