#!/usr/bin/env python3
"""Confere os arquivos exportados pelo Lume com o Pillow (decodificador independente).

Uso: check_exports.py <exportado.jpg> <exportado.png> [estudio.wav]
O JPEG e o PNG vem da mesma revelacao; o PNG e sem perdas, entao a diferenca
mede so a perda do JPEG (PSNR minimo de 32 dB na qualidade 90).
"""
import array
import math
import sys
import wave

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
    if len(sys.argv) > 3:
        with wave.open(sys.argv[3], "rb") as w:
            ch, sw, fr, n = w.getnchannels(), w.getsampwidth(), w.getframerate(), w.getnframes()
            data = array.array("h", w.readframes(n))
        r = math.sqrt(sum(v * v for v in data) / max(1, len(data))) if data else 0
        if ch != 2 or sw != 2 or fr != 44100 or n < 44100 * 8 or r < 300:
            print(f"  [FALHA] WAV do Estudio: {ch} canais, {sw * 8} bits, {fr} Hz, {n} quadros, RMS {r:.0f}")
            ok = False
        else:
            print(f"  [OK] modulo wave do Python le o WAV do Estudio: {ch} canais, {sw * 8} bits, {fr} Hz, {n / fr:.1f} s, RMS {r:.0f}")
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
