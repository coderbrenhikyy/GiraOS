#!/usr/bin/env python3
def _gira_read(*a, **kw):
    with open(*a, **kw) as _rf:
        return _rf.read()

"""Confere arquivos exportados pelos apps com decodificadores independentes.

Uso: check_exports.py <exportado.jpg> <exportado.png> [estudio.wav] [--revela <video.mp4> <quadros.yuv> <trilha.wav>]
O JPEG e o PNG vem da mesma revelacao (Lume); o PNG e sem perdas, entao a diferenca
mede so a perda do JPEG (PSNR minimo de 32 dB na qualidade 90).
Revela: o ffmpeg decodifica o MP4 exportado (H.264 + FLAC); o video precisa sair
igual, bit a bit, aos quadros que o proprio GiraOS decodificou, e o audio FLAC igual
a mistura exportada em WAV.
"""
import array
import math
import shutil
import subprocess
import sys
import tempfile
import wave

from PIL import Image


def check_revela(mp4, yuv, wav):
    if not shutil.which("ffmpeg"):
        print("  [aviso] ffmpeg ausente: MP4 do Revela nao conferido")
        return True
    ok = True
    with tempfile.TemporaryDirectory() as tmp:
        v = tmp + "/v.yuv"
        a = tmp + "/a.s16"
        subprocess.run(["ffmpeg", "-y", "-v", "error", "-i", mp4, "-map", "0:v", "-f", "rawvideo", "-pix_fmt", "yuv420p", v], check=True)
        subprocess.run(["ffmpeg", "-y", "-v", "error", "-i", mp4, "-map", "0:a", "-f", "s16le", a], check=True)
        got, want = _gira_read(v, "rb"), _gira_read(yuv, "rb")
        if got != want:
            print(f"  [FALHA] Revela: video do MP4 decodificado pelo ffmpeg ({len(got)} B) difere do GiraOS ({len(want)} B)")
            ok = False
        else:
            print(f"  [OK] ffmpeg decodifica o MP4 do Revela igual ao GiraOS, bit a bit ({len(got) // (640 * 360 * 3 // 2)} quadros H.264)")
        with wave.open(wav, "rb") as w:
            pcm = w.readframes(w.getnframes())
        fl = _gira_read(a, "rb")
        if fl != pcm:
            print(f"  [FALHA] Revela: audio FLAC do MP4 ({len(fl)} B) difere da mistura em WAV ({len(pcm)} B)")
            ok = False
        else:
            print(f"  [OK] audio FLAC do MP4 (via ffmpeg) igual a mistura exportada em WAV ({len(pcm) // 4} amostras, sem perdas)")
    return ok


def check_gif(path):
    im = Image.open(path)
    n = getattr(im, "n_frames", 1)
    if im.format != "GIF" or not getattr(im, "is_animated", False) or n < 6:
        print(f"  [FALHA] GIF animado: formato={im.format} animado={getattr(im, 'is_animated', False)} quadros={n}")
        return False
    im.seek(0)
    f0 = im.convert("RGB").tobytes()
    im.seek(n - 1)
    fl = im.convert("RGB").tobytes()
    diff = sum(1 for a, b in zip(f0, fl) if abs(a - b) > 4)
    if diff == 0:
        print(f"  [FALHA] GIF animado {im.size[0]}x{im.size[1]} ({n} quadros): quadro 0 identico ao ultimo")
        return False
    print(f"  [OK] Pillow decodifica o GIF animado {im.size[0]}x{im.size[1]} ({n} quadros, {diff} canais distintos entre inicio e fim)")
    return True


def main():
    revela = None
    gif_path = None
    if "--gif" in sys.argv:
        i = sys.argv.index("--gif")
        gif_path = sys.argv[i + 1]
        sys.argv = sys.argv[:i] + sys.argv[i + 2:]
    if "--revela" in sys.argv:
        i = sys.argv.index("--revela")
        revela = sys.argv[i + 1:i + 4]
        sys.argv = sys.argv[:i] + sys.argv[i + 4:]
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
    if revela and not check_revela(*revela):
        ok = False
    if gif_path and not check_gif(gif_path):
        ok = False
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()

