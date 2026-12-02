#!/usr/bin/env python3
"""Confere os arquivos exportados pelo Lume com o Pillow (decodificador independente).

Uso: check_exports.py <exportado.jpg> <exportado.png>
O JPEG e o PNG vem da mesma revelacao; o PNG e sem perdas, entao a diferenca
mede so a perda do JPEG (PSNR minimo de 32 dB na qualidade 90).
"""
import math
import sys

from PIL import Image


def main():
    jpg, png = sys.argv[1], sys.argv[2]
    j = Image.open(jpg)
    j.load()
    p = Image.open(png)
    p.load()
    ok = True
    if j.format != "JPEG" or p.format != "PNG" or j.size != p.size:
        print(f"  [FALHA] formatos/tamanhos: {j.format} {j.size} / {p.format} {p.size}")
        ok = False
    else:
        a = j.convert("RGB").tobytes()
        b = p.convert("RGB").tobytes()
        mse = sum((x - y) ** 2 for x, y in zip(a, b)) / len(a)
        psnr = 99.0 if mse == 0 else 10 * math.log10(255 * 255 / mse)
        if psnr < 32:
            print(f"  [FALHA] JPEG difere demais do PNG: PSNR {psnr:.1f} dB")
            ok = False
        else:
            print(f"  [OK] Pillow abre o JPEG e o PNG {j.size[0]}x{j.size[1]}; PSNR JPEG x PNG = {psnr:.1f} dB")
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
