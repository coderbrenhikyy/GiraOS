#!/usr/bin/env python3
"""Fixtures de midia do GiraOS Elite 1.0: imagens (PNG em todos os tipos de
cor, PNG entrelacado Adam7 escrito a mao, BMP, PPM, QOI) e um site HTML local
para o Navegador. Uso: media_fixtures.py <pasta_disk>"""
import os, sys, struct, zlib, math

def png_chunk(t, data):
    return struct.pack(">I", len(data)) + t + data + struct.pack(">I", zlib.crc32(t + data) & 0xFFFFFFFF)

def write_png(path, w, h, rows, ctype, depth=8, interlace=False, plte=None, trns=None):
    """rows: lista de bytes por linha ja no formato do tipo de cor."""
    ch = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}[ctype]
    bpp_bits = ch * depth
    def pack_rows(rws):
        out = b""
        for r in rws:
            out += b"\x00" + r
        return out
    if not interlace:
        raw = pack_rows(rows)
    else:
        X0, Y0, DX, DY = [0, 4, 0, 2, 0, 1, 0], [0, 0, 4, 0, 2, 0, 1], [8, 8, 4, 4, 2, 2, 1], [8, 8, 8, 4, 4, 2, 2]
        bpp = max(1, bpp_bits // 8)
        raw = b""
        for p in range(7):
            sub = []
            for y in range(Y0[p], h, DY[p]):
                line = b""
                for x in range(X0[p], w, DX[p]):
                    line += rows[y][x * bpp:(x + 1) * bpp]
                if line:
                    sub.append(line)
            raw += pack_rows(sub)
    ihdr = struct.pack(">IIBBBBB", w, h, depth, ctype, 0, 0, 1 if interlace else 0)
    data = b"\x89PNG\r\n\x1a\n" + png_chunk(b"IHDR", ihdr)
    if plte:
        data += png_chunk(b"PLTE", plte)
    if trns:
        data += png_chunk(b"tRNS", trns)
    data += png_chunk(b"IDAT", zlib.compress(raw, 9)) + png_chunk(b"IEND", b"")
    with open(path, "wb") as f:
        f.write(data)

def landscape(w, h):
    """Paisagem ao entardecer (RGB)."""
    rows = []
    for y in range(h):
        r = bytearray()
        v = y / h
        for x in range(w):
            u = x / w
            # ceu
            R = int(255 * (0.20 + 0.75 * v)); G = int(255 * (0.25 + 0.35 * v)); B = int(255 * (0.55 - 0.25 * v))
            sun = max(0.0, 1 - ((u - 0.68) ** 2 + (v - 0.48) ** 2 * 1.6) / 0.012)
            R = min(255, R + int(120 * sun)); G = min(255, G + int(110 * sun)); B = min(255, B + int(60 * sun))
            for k, (base, amp, freq, col) in enumerate([(0.58, 0.06, 7, (90, 40, 80)), (0.70, 0.05, 11, (60, 26, 60)), (0.82, 0.04, 17, (32, 16, 40))]):
                if v > base + amp * math.sin(u * freq + k):
                    R, G, B = col
            r += bytes((max(0, R), max(0, G), max(0, B)))
        rows.append(bytes(r))
    return rows

def qoi_encode(rgb):
    """Codificador QOI completo (indice, diferenca, luma, repeticao). rgb: array HxWx3 uint8."""
    h, w = rgb.shape[0], rgb.shape[1]
    out = bytearray(b"qoif" + struct.pack(">II", w, h) + bytes((3, 0)))
    idx = [(0, 0, 0, 0)] * 64
    pr, pg, pb, pa = 0, 0, 0, 255
    run = 0
    flat = rgb.reshape(-1, 3).tolist()
    n = len(flat)
    for i, (r, g, b) in enumerate(flat):
        if r == pr and g == pg and b == pb:
            run += 1
            if run == 62 or i == n - 1:
                out.append(0xC0 | (run - 1)); run = 0
            continue
        if run:
            out.append(0xC0 | (run - 1)); run = 0
        h6 = (r * 3 + g * 5 + b * 7 + 255 * 11) % 64
        if idx[h6] == (r, g, b, 255):
            out.append(h6)
        else:
            idx[h6] = (r, g, b, 255)
            dr, dg, db = (r - pr + 128) % 256 - 128, (g - pg + 128) % 256 - 128, (b - pb + 128) % 256 - 128
            dr_dg, db_dg = dr - dg, db - dg
            if -2 <= dr <= 1 and -2 <= dg <= 1 and -2 <= db <= 1:
                out.append(0x40 | ((dr + 2) << 4) | ((dg + 2) << 2) | (db + 2))
            elif -32 <= dg <= 31 and -8 <= dr_dg <= 7 and -8 <= db_dg <= 7:
                out.append(0x80 | (dg + 32)); out.append(((dr_dg + 8) << 4) | (db_dg + 8))
            else:
                out += bytes((0xFE, r, g, b))
        pr, pg, pb = r, g, b
    out += b"\x00" * 7 + b"\x01"
    return bytes(out)

def write_gvq(path, frames, fps):
    """Video GVQ1 do GiraOS: cabecalho, tabela de deslocamentos e quadros QOI."""
    enc = [qoi_encode(f) for f in frames]
    h, w = frames[0].shape[0], frames[0].shape[1]
    n = len(enc)
    head = b"GVQ1" + struct.pack("<HHHH", w, h, fps, n)
    off = len(head) + 4 * (n + 1)
    table = []
    for e in enc:
        table.append(off); off += len(e)
    table.append(off)
    with open(path, "wb") as f:
        f.write(head + b"".join(struct.pack("<I", t) for t in table) + b"".join(enc))

def video_sunset(np, W=256, H=144, N=48):
    ys, xs = np.mgrid[0:H, 0:W].astype(np.float32)
    frames = []
    hz = H * 0.58
    for k in range(N):
        t = k / N
        sun_x, sun_y = W * 0.62, hz - 18 + 14 * t
        sky = np.clip(ys / hz, 0, 1)[..., None]
        top, bot = np.array([28, 40, 92], np.float32), np.array([255, 140, 60], np.float32)
        img = top * (1 - sky) + bot * sky
        d = np.sqrt((xs - sun_x) ** 2 + (ys - sun_y) ** 2)
        glow = np.exp(-d / 26.0)[..., None] * np.array([255, 170, 90], np.float32) * 0.9
        img = img + glow
        disk = (d < 9.0)[..., None]
        img = np.where(disk, np.array([255, 248, 225], np.float32), img)
        # mar
        sea = ys >= hz
        depth = np.clip((ys - hz) / (H - hz), 0, 1)[..., None]
        seac = np.array([40, 44, 80], np.float32) * (1 - depth) + np.array([10, 14, 32], np.float32) * depth
        spark = (np.sin(xs * 0.9 + k * 0.7) * np.sin(ys * 2.3 - k * 0.5) > 0.86) & (np.abs(xs - sun_x) < 16 + (ys - hz) * 0.6)
        seac = np.where(spark[..., None], np.array([255, 236, 200], np.float32), seac)
        img = np.where(sea[..., None], seac, img)
        # montanhas
        ridge = hz - 10 - 9 * np.sin(xs * 0.035 + 1.3) - 5 * np.sin(xs * 0.11)
        mount = (ys > ridge) & (ys < hz) & (xs < W * 0.45)
        img = np.where(mount[..., None], np.array([34, 20, 40], np.float32), img)
        frames.append(np.clip(img, 0, 255).astype(np.uint8))
    return frames

def video_city(np, W=256, H=144, N=48):
    ys, xs = np.mgrid[0:H, 0:W].astype(np.float32)
    rng = np.random.default_rng(7)
    bokeh = [(rng.uniform(0, W), rng.uniform(10, H * 0.6), rng.uniform(5, 13), rng.choice([0, 1, 2, 3]), rng.uniform(-1.5, 1.5)) for _ in range(14)]
    cols = [np.array(c, np.float32) for c in ([255, 190, 90], [255, 80, 120], [90, 170, 255], [255, 240, 200])]
    bld = []
    x = 0
    while x < W:
        bw = int(rng.uniform(18, 40)); bh = int(rng.uniform(40, 110))
        bld.append((x, bw, bh)); x += bw + 2
    frames = []
    for k in range(N):
        g = np.clip(ys / H, 0, 1)[..., None]
        img = np.array([8, 10, 26], np.float32) * (1 - g) + np.array([26, 18, 40], np.float32) * g
        for (bx, by, r, ci, v) in bokeh:
            cx = (bx + v * k * 1.6) % W
            d = np.sqrt((xs - cx) ** 2 + (ys - by) ** 2)
            a = np.clip(r - d, 0, 1)[..., None] * 0.55
            img = img * (1 - a) + cols[ci] * a
        for (bx, bw, bh) in bld:
            top = H - bh
            m = (xs >= bx) & (xs < bx + bw) & (ys >= top)
            img = np.where(m[..., None], np.array([14, 14, 22], np.float32), img)
            win = m & ((xs - bx) % 6 < 3) & ((ys - top) % 8 < 4) & (((xs * 7 + ys * 13 + bx) % 5) < 2)
            img = np.where(win[..., None], np.array([255, 210, 120], np.float32), img)
        lamp = np.sqrt((xs - W * 0.78) ** 2 + (ys - H * 0.42) ** 2)
        img = img + np.exp(-lamp / 6.0)[..., None] * np.array([255, 230, 190], np.float32)
        frames.append(np.clip(img, 0, 255).astype(np.uint8))
    return frames

def make_videos(disk):
    try:
        import numpy as np
    except ImportError:
        print("numpy ausente: videos de teste nao gerados")
        return
    vid = os.path.join(disk, "videos")
    os.makedirs(vid, exist_ok=True)
    write_gvq(os.path.join(vid, "por_do_sol.gvq"), video_sunset(np), 24)
    write_gvq(os.path.join(vid, "luzes_da_cidade.gvq"), video_city(np), 24)

def make(disk):
    make_videos(disk)
    fotos = os.path.join(disk, "fotos")
    site = os.path.join(disk, "site")
    os.makedirs(fotos, exist_ok=True)
    os.makedirs(os.path.join(site, "img"), exist_ok=True)
    # PNG RGB 8 bits
    W, H = 640, 400
    land = landscape(W, H)
    write_png(os.path.join(fotos, "entardecer.png"), W, H, land, 2)
    make_jpeg_vectors(os.path.dirname(os.path.abspath(disk)), disk, land, W, H)
    make_h264_vectors(os.path.dirname(os.path.abspath(disk)), disk)
    # PNG entrelacado (Adam7) com o mesmo conteudo
    write_png(os.path.join(fotos, "entardecer_adam7.png"), W, H, land, 2, interlace=True)
    # PNG RGBA com transparencia (circulos coloridos)
    rows = []
    for y in range(256):
        r = bytearray()
        for x in range(256):
            a = 0; R = G = B = 0
            for (cx, cy, col) in [(100, 100, (255, 80, 120)), (156, 100, (80, 160, 255)), (128, 150, (90, 220, 140))]:
                d = math.hypot(x - cx, y - cy)
                if d < 64:
                    t = min(1.0, (64 - d) / 2)
                    R = int(R * (1 - t * 0.6) + col[0] * t * 0.6); G = int(G * (1 - t * 0.6) + col[1] * t * 0.6); B = int(B * (1 - t * 0.6) + col[2] * t * 0.6)
                    a = max(a, int(255 * min(1.0, t)))
            r += bytes((min(255, R), min(255, G), min(255, B), a))
        rows.append(bytes(r))
    write_png(os.path.join(fotos, "circulos_transparentes.png"), 256, 256, rows, 6)
    # PNG paleta 4 bits
    pal = bytes(c for i in range(16) for c in (i * 16, 255 - i * 12, 128 + i * 7))
    rows = []
    for y in range(128):
        r = bytearray()
        for x in range(0, 128, 2):
            a, b = (x // 8 + y // 8) % 16, ((x + 1) // 8 + y // 8) % 16
            r.append((a << 4) | b)
        rows.append(bytes(r))
    write_png(os.path.join(fotos, "paleta_4bits.png"), 128, 128, rows, 3, depth=4, plte=pal)
    # PNG cinza 16 bits
    rows = [b"".join(struct.pack(">H", int(65535 * (x / 199) * (y / 99))) for x in range(200)) for y in range(100)]
    write_png(os.path.join(fotos, "cinza_16bits.png"), 200, 100, rows, 0, depth=16)
    # BMP 24 bits
    bw, bh = 320, 200
    stride = (bw * 3 + 3) // 4 * 4
    px = bytearray()
    for y in range(bh - 1, -1, -1):
        row = bytearray()
        for x in range(bw):
            row += bytes((int(255 * x / bw), int(255 * y / bh), 160))
        row += b"\x00" * (stride - bw * 3)
        px += row
    hdr = b"BM" + struct.pack("<IHHI", 54 + len(px), 0, 0, 54) + struct.pack("<IiiHHIIiiII", 40, bw, bh, 1, 24, 0, len(px), 2835, 2835, 0, 0)
    with open(os.path.join(fotos, "degrade.bmp"), "wb") as f:
        f.write(hdr + px)
    # PPM P6
    with open(os.path.join(fotos, "xadrez.ppm"), "wb") as f:
        f.write(b"P6\n# GiraOS\n64 64\n255\n" + bytes(c for y in range(64) for x in range(64) for c in ((255, 200, 0) if (x // 8 + y // 8) % 2 else (30, 30, 60))))
    # QOI (somente QOI_OP_RGB, valido pela especificacao)
    qw, qh = 96, 64
    q = b"qoif" + struct.pack(">II", qw, qh) + bytes((3, 0))
    for y in range(qh):
        for x in range(qw):
            q += bytes((0xFE, (x * 2) & 255, (y * 4) & 255, 200))
    q += b"\x00" * 7 + b"\x01"
    with open(os.path.join(fotos, "teste.qoi"), "wb") as f:
        f.write(q)
    # site local para o Navegador
    bw2, bh2 = 480, 120
    banner = []
    for y in range(bh2):
        r = bytearray()
        for x in range(bw2):
            t = x / bw2
            r += bytes((int(40 + 180 * t), int(90 + 60 * (1 - t)), int(230 - 80 * t)))
        banner.append(bytes(r))
    write_png(os.path.join(site, "img", "banner.png"), bw2, bh2, banner, 2)
    with open(os.path.join(site, "index.html"), "w", encoding="utf-8") as f:
        f.write("""<!doctype html><html><head><title>Site de exemplo do GiraOS</title><style>body{font-family:sans}</style></head><body>
<img src="img/banner.png" alt="banner">
<h1>Bem-vindo ao site de exemplo</h1>
<p>Esta página está no volume de boot (<code>giraos_disk/site/index.html</code>) e é exibida pelo
<b>Navegador Gira</b>, um renderizador HTML escrito do zero para o <em>GiraOS Elite 1.0</em>.</p>
<h2>Recursos suportados</h2>
<ul><li>Títulos, parágrafos e <b>negrito</b></li><li>Listas numeradas e com marcadores</li>
<li>Tabelas simples, <code>código</code> e citações</li><li>Imagens PNG, BMP, PPM e QOI</li></ul>
<h2>Passos</h2><ol><li>Abra o app Arquivos</li><li>Entre em <i>Disco de boot</i></li><li>Dê dois cliques em um arquivo .html</li></ol>
<h2>Tabela</h2><table><tr><th>Arquitetura</th><th>Imagem UEFI</th></tr><tr><td>x86_64</td><td>BOOTX64.EFI</td></tr><tr><td>ARM64</td><td>BOOTAA64.EFI</td></tr></table>
<blockquote>“Um sistema operacional autoral, do bootloader à fonte tipográfica.”</blockquote>
<pre>int main(void) {
    printf("ola, GiraOS!\\n");
    return 0;
}</pre>
<hr><p>Veja também a página <a href="sobre.html">Sobre este site</a> &middot; <a href="gira://inicio">Início</a></p>
</body></html>
""")
    with open(os.path.join(site, "sobre.html"), "w", encoding="utf-8") as f:
        f.write("""<html><head><title>Sobre</title></head><body><h1>Sobre este site</h1>
<p>Página de teste de navegação por links relativos. <a href="index.html">&larr; Voltar</a></p></body></html>
""")

def make_jpeg_vectors(base, disk, land, W, H):
    """Vetores de teste JPEG gravados pelo Pillow (libjpeg-turbo, implementacao independente).

    Para cada arquivo, a decodificacao do proprio Pillow vira a referencia (.ppm) com que o
    leitor do GiraOS e comparado. Tambem grava uma foto com orientacao Exif 6 no disco.
    """
    try:
        from PIL import Image, ImageOps
    except ImportError:
        print("  [aviso] Pillow ausente: vetores JPEG nao gerados")
        return
    out = os.path.join(base, "jpeg")
    os.makedirs(out, exist_ok=True)
    src = Image.frombytes("RGB", (W, H), b"".join(land))
    small = src.resize((160, 100), Image.LANCZOS)
    odd = src.resize((33, 17), Image.LANCZOS)
    vectors = [
        ("q90_420", small, dict(quality=90, subsampling=2)),
        ("q95_444", small, dict(quality=95, subsampling=0)),
        ("q75_422", small, dict(quality=75, subsampling=1)),
        ("q100", small, dict(quality=100, subsampling=0)),
        ("cinza", small.convert("L"), dict(quality=90)),
        ("reinicio", small, dict(quality=90, subsampling=2, restart_marker_blocks=3)),
        ("impar", odd, dict(quality=90, subsampling=2)),
        ("progressivo", small, dict(quality=90, subsampling=2, progressive=True)),
        ("progressivo_444", small, dict(quality=95, subsampling=0, progressive=True)),
    ]
    for name, im, kw in vectors:
        path = os.path.join(out, name + ".jpg")
        im.save(path, "JPEG", **kw)
        ref = Image.open(path).convert("RGB")
        ref.save(os.path.join(out, name + ".ppm"))
    ex = Image.Exif()
    ex[0x0112] = 6
    small.save(os.path.join(out, "exif6.jpg"), "JPEG", quality=90, exif=ex.tobytes())
    ImageOps.exif_transpose(Image.open(os.path.join(out, "exif6.jpg"))).convert("RGB").save(os.path.join(out, "exif6.ppm"))
    # foto "de camera" segurada em pe: o sensor grava deitado (girado 90 graus anti-horario) e
    # marca orientacao 6; o leitor gira 90 graus horario e a foto aparece em pe (320 x 400)
    ex2 = Image.Exif()
    ex2[0x0112] = 6
    upright = src.crop((160, 0, 480, 400))
    upright.transpose(Image.ROTATE_90).save(os.path.join(disk, "fotos", "camera_vertical.jpg"), "JPEG", quality=88, exif=ex2.tobytes())


def make_h264_vectors(base, disk):
    """Vetores H.264/MP4 gravados pelo ffmpeg (libx264, perfil Baseline) e a decodificacao do
    proprio ffmpeg (.yuv, 4:2:0 planar, ja recortado) como referencia bit a bit para o leitor
    do GiraOS. Tambem grava os videos MP4 de exemplo usados pelo Revela."""
    import shutil, subprocess
    if not shutil.which("ffmpeg"):
        print("  [aviso] ffmpeg ausente: vetores H.264 nao gerados")
        return
    out = os.path.join(base, "h264")
    os.makedirs(out, exist_ok=True)
    def ff(args):
        subprocess.run(["ffmpeg", "-y", "-hide_banner", "-loglevel", "error", "-nostdin"] + args, check=True)
    x264 = ["-c:v", "libx264", "-profile:v", "baseline", "-pix_fmt", "yuv420p", "-bf", "0"]
    vectors = [
        # nome, largura, altura, quadros, fonte extra, parametros
        ("basico", 200, 120, 24, "", ["-crf", "23", "-g", "12"]),
        ("refs_fatias", 176, 144, 30, "", ["-crf", "20", "-x264-params", "ref=4:slices=3:keyint=15:min-keyint=15:scenecut=0"]),
        ("qp_baixo", 96, 64, 6, ",noise=alls=40:allf=t", ["-qp", "2"]),
        ("qp_alto", 96, 64, 8, "", ["-qp", "51"]),
        ("desbloqueio", 128, 96, 12, ",noise=alls=12:allf=t", ["-crf", "30", "-x264-params", "deblock=3,-3"]),
        ("sem_desbloqueio", 128, 96, 12, "", ["-crf", "26", "-x264-params", "no-deblock=1"]),
        ("intra_restrito", 96, 64, 40, "", ["-crf", "24", "-x264-params", "constrained-intra=1:intra-refresh=1:keyint=10"]),
        ("particoes", 160, 96, 16, ",noise=alls=8:allf=t", ["-crf", "16", "-x264-params", "partitions=all:subme=9:me=umh:ref=3:mixed-refs=1:trellis=2"]),
        ("mandelbrot", 128, 96, 20, "", ["-crf", "22", "-x264-params", "ref=2:partitions=all"]),
    ]
    for name, w, h, n, extra, args in vectors:
        mp4 = os.path.join(out, name + ".mp4")
        src = ("mandelbrot=size=%dx%d:rate=24" if name == "mandelbrot" else "testsrc2=size=%dx%d:rate=24") % (w, h)
        ff(["-f", "lavfi", "-i", src + extra, "-frames:v", str(n)] + x264 + args + ["-an", mp4])
        ff(["-i", mp4, "-f", "rawvideo", "-pix_fmt", "yuv420p", os.path.join(out, name + ".yuv")])
    # o mesmo fluxo em Annex B (codigos de inicio), sem contêiner
    ff(["-i", os.path.join(out, "basico.mp4"), "-c:v", "copy", "-bsf:v", "h264_mp4toannexb", "-f", "h264", os.path.join(out, "basico.264")])
    # audio dentro do MP4: MP3, FLAC e PCM (suportados) e AAC (recusado com mensagem clara)
    tone = "aevalsrc=0.4*sin(2*PI*440*t)|0.3*sin(2*PI*660*t):s=44100:d=1.5"
    small = ["-f", "lavfi", "-i", "testsrc2=size=96x64:rate=24", "-f", "lavfi", "-i", tone, "-t", "1.5"] + x264 + ["-crf", "28"]
    ff(small + ["-c:a", "libmp3lame", "-b:a", "128k", os.path.join(out, "com_mp3.mp4")])
    ff(small + ["-c:a", "flac", "-strict", "-2", os.path.join(out, "com_flac.mp4")])
    ff(small + ["-c:a", "pcm_s16le", os.path.join(out, "com_pcm.mov")])
    ff(small + ["-c:a", "aac", "-b:a", "96k", os.path.join(out, "com_aac.mp4")])
    for name in ("com_mp3.mp4", "com_flac.mp4", "com_pcm.mov"):
        ff(["-i", os.path.join(out, name), "-map", "0:a", "-f", "s16le", "-ac", "2", "-ar", "44100", os.path.join(out, name + ".s16")])
    ff(["-i", os.path.join(out, "com_mp3.mp4"), "-map", "0:v", "-f", "rawvideo", "-pix_fmt", "yuv420p", os.path.join(out, "com_mp3.yuv")])
    # perfil High (CABAC, quadros B): o leitor precisa recusar com mensagem clara
    ff(["-f", "lavfi", "-i", "testsrc2=size=96x64:rate=24", "-frames:v", "8", "-c:v", "libx264", "-profile:v", "high", "-pix_fmt", "yuv420p", os.path.join(out, "high.mp4")])
    # videos de exemplo do Revela: H.264 Baseline + MP3, gerados a partir das cenas sinteticas
    try:
        import numpy as np
    except ImportError:
        return
    vid = os.path.join(disk, "videos")
    os.makedirs(vid, exist_ok=True)
    def encode(frames, fps, path, audio_expr, dur):
        hh, ww = frames[0].shape[0], frames[0].shape[1]
        cmd = ["ffmpeg", "-y", "-hide_banner", "-loglevel", "error", "-f", "rawvideo", "-pix_fmt", "rgb24", "-s", "%dx%d" % (ww, hh), "-r", str(fps), "-i", "-",
               "-f", "lavfi", "-i", "aevalsrc=%s:s=44100:d=%.3f" % (audio_expr, dur), "-shortest"] + x264 + ["-crf", "24", "-g", "24", "-c:a", "libmp3lame", "-b:a", "96k", path]
        subprocess.run(cmd, input=b"".join(f.tobytes() for f in frames), check=True)
    waves = "0.25*(0.6+0.4*sin(2*PI*0.25*t))*sin(2*PI*110*t+2*sin(2*PI*0.5*t))|0.25*(0.6+0.4*sin(2*PI*0.25*t+1))*sin(2*PI*111*t+2*sin(2*PI*0.5*t))"
    encode(video_sunset(np, 320, 180, 72), 24, os.path.join(vid, "mar_ao_entardecer.mp4"), waves, 3.0)
    city = "0.18*sin(2*PI*196*t)*(0.5+0.5*sin(2*PI*2*t))|0.18*sin(2*PI*247*t)*(0.5+0.5*sin(2*PI*2*t+1.5))"
    encode(video_city(np, 320, 180, 72), 24, os.path.join(vid, "cidade_a_noite.mp4"), city, 3.0)


def write_list(out_dir):
    disk = os.path.join(out_dir, "disk")
    with open(os.path.join(out_dir, "disk.lst"), "w") as lst:
        for root, dirs, files in os.walk(disk):
            dirs.sort(); files.sort()
            rel = os.path.relpath(root, disk)
            if rel != ".":
                lst.write(rel.replace(os.sep, "/") + "/\n")
            for f in files:
                lst.write(os.path.relpath(os.path.join(root, f), disk).replace(os.sep, "/") + "\n")

if __name__ == "__main__":
    out = sys.argv[1]
    make(os.path.join(out, "disk"))
    write_list(out)
    print("midia gerada em", out)
