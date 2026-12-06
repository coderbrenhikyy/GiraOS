#!/usr/bin/env python3
"""GiraOS Elite v0.4.1 — gera os arquivos de teste REAIS usados pelo simulador.

Audio: codificado pelo ffmpeg (libmp3lame, flac, libvorbis, aac) + PCM de referencia
decodificado pelo proprio ffmpeg. Compactados: zipfile/tarfile/gzip da stdlib.
RAR4/RAR5 (armazenados), imagens FAT16/FAT32 e DEX/APK sao montados aqui byte a
byte. Binarios ELF/PE/Mach-O sao compilados pelo clang/lld do sistema.
"""
import gzip, io, os, shutil, struct, subprocess, sys, tarfile, tempfile, zipfile, zlib, hashlib, math

OUT = sys.argv[1] if len(sys.argv) > 1 else "build/fixtures"
HERE = os.path.dirname(os.path.abspath(__file__))
os.makedirs(OUT, exist_ok=True)
disk = os.path.join(OUT, "disk")           # simula o volume FAT de boot (/giraos_disk)
shutil.rmtree(disk, ignore_errors=True)
os.makedirs(disk)


SKIPPED = []
def run(cmd, **kw):
    # versao tolerante (auditoria): sem clang/lld no ambiente, pula so esses binarios
    try:
        subprocess.run(cmd, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, **kw)
    except (FileNotFoundError, subprocess.CalledProcessError) as e:
        if cmd and str(cmd[0]).split('/')[-1].startswith(('clang', 'ld.lld', 'ld64.lld', 'lld', 'llvm')):
            SKIPPED.append(' '.join(map(str, cmd[:3]))); return
        raise


def write(path, data, mode="wb"):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, mode) as f:
        f.write(data)

# ------------------------------------------------------------------ audio
aud = os.path.join(disk, "musicas")
os.makedirs(aud, exist_ok=True)
SRC = ("aevalsrc=0.45*sin(2*PI*440*t)+0.2*sin(2*PI*1250*t)|0.45*sin(2*PI*660*t)+0.15*sin(2*PI*(200+900*t)*t)"
       ":s=44100:d=2.5")
meta = ["-metadata", "title=Tom de Teste", "-metadata", "artist=GiraAudio", "-metadata", "album=Fixtures v0.4.1"]

def ff(args, out):
    run(["ffmpeg", "-y", "-hide_banner", "-loglevel", "error", "-f", "lavfi", "-i", SRC] + args + [out])

def ref(src, out, ch, rate):
    run(["ffmpeg", "-y", "-hide_banner", "-loglevel", "error", "-i", src, "-f", "s16le", "-ac", str(ch), "-ar", str(rate), out])

audio_cases = [
    ("wav_s16_estereo.wav", ["-c:a", "pcm_s16le"] + meta, 2, 44100),
    ("wav_u8_mono.wav", ["-ac", "1", "-ar", "22050", "-c:a", "pcm_u8"], 1, 22050),
    ("wav_s24_estereo.wav", ["-ar", "48000", "-c:a", "pcm_s24le"], 2, 48000),
    ("wav_s32_mono.wav", ["-ac", "1", "-ar", "16000", "-c:a", "pcm_s32le"], 1, 16000),
    ("wav_f32_estereo.wav", ["-c:a", "pcm_f32le"], 2, 44100),
    ("flac_16_estereo.flac", ["-c:a", "flac", "-compression_level", "8"] + meta, 2, 44100),
    ("flac_24_mono.flac", ["-ac", "1", "-ar", "48000", "-sample_fmt", "s32", "-c:a", "flac", "-bits_per_raw_sample", "24"], 1, 48000),
    ("mp3_128k_estereo.mp3", ["-c:a", "libmp3lame", "-b:a", "128k"] + meta, 2, 44100),
    ("mp3_vbr_mono.mp3", ["-ac", "1", "-c:a", "libmp3lame", "-q:a", "4"], 1, 44100),
    ("ogg_vorbis_estereo.ogg", ["-c:a", "libvorbis", "-q:a", "4"] + meta, 2, 44100),
    ("aac_lc_estereo.aac", ["-c:a", "aac", "-b:a", "128k", "-write_id3v2", "1"] + meta, 2, 44100),
    ("aac_lc_mono.aac", ["-ac", "1", "-ar", "22050", "-c:a", "aac", "-b:a", "48k"], 1, 22050),
    ("m4a_aac_estereo.m4a", ["-ar", "48000", "-c:a", "aac", "-b:a", "160k"] + meta, 2, 48000),
]
refdir = os.path.join(OUT, "ref")
os.makedirs(refdir, exist_ok=True)
for name, args, ch, rate in audio_cases:
    p = os.path.join(aud, name)
    ff(args, p)
    ref(p, os.path.join(refdir, name + ".s16"), ch, rate)

# ------------------------------------------------------------------ AAC: vetores por ferramenta
# Cada arquivo exercita algo diferente do decodificador AAC-LC (janelas curtas, TNS, PNS,
# intensidade, M/S, taxas de 8 a 96 kHz, 5.1) e tem o PCM de referencia do ffmpeg.
aacdir = os.path.join(OUT, "aac")
os.makedirs(aacdir, exist_ok=True)
TONE = "0.45*sin(2*PI*440*t)+0.2*sin(2*PI*1250*t)|0.45*sin(2*PI*660*t)+0.15*sin(2*PI*(200+900*t)*t)"
CLK = ("if(lt(mod(t\\,0.3)\\,0.004)\\,0.9*sin(2*PI*2500*t)\\,0.05*sin(2*PI*300*t))|"
       "if(lt(mod(t+0.1\\,0.3)\\,0.004)\\,0.9*sin(2*PI*1800*t)\\,0.05*sin(2*PI*500*t))")
def ffa(src, args, out):
    run(["ffmpeg", "-y", "-hide_banner", "-loglevel", "error", "-f", "lavfi", "-i", src] + args + [os.path.join(aacdir, out)])
aac_vectors = [
    ("transientes48.aac", "aevalsrc=%s:s=48000:d=2" % CLK, ["-c:a", "aac", "-b:a", "160k"], 2),
    ("transientes11.aac", "aevalsrc=%s:s=11025:d=2" % CLK, ["-c:a", "aac", "-b:a", "32k"], 2),
    ("ruido32.aac", "anoisesrc=d=2:c=pink:r=32000:a=0.3", ["-ac", "2", "-c:a", "aac", "-b:a", "48k"], 2),
    ("tom96.aac", "aevalsrc=%s:s=96000:d=1.5" % TONE, ["-c:a", "aac", "-b:a", "256k"], 2),
    ("tom8_mono.aac", "aevalsrc=%s:s=8000:d=2" % TONE, ["-ac", "1", "-c:a", "aac", "-b:a", "24k"], 1),
    ("tom16_tns.aac", "aevalsrc=%s:s=16000:d=2" % TONE, ["-c:a", "aac", "-b:a", "40k"], 2),
    ("intensidade44.aac", "anoisesrc=d=2:c=white:r=44100:a=0.2,aformat=channel_layouts=stereo", ["-c:a", "aac", "-b:a", "32k"], 2),
]
for name, src, args, ch in aac_vectors:
    ffa(src, args, name)
    run(["ffmpeg", "-y", "-hide_banner", "-loglevel", "error", "-i", os.path.join(aacdir, name), "-f", "s16le", os.path.join(aacdir, name + ".s16")])
# 5.1: a referencia e o downmix do proprio ffmpeg (filtro pan) com os pesos do GiraOS
ffa("aevalsrc=0.3*sin(2*PI*220*t)|0.3*sin(2*PI*330*t)|0.3*sin(2*PI*440*t)|0.1*sin(2*PI*55*t)|0.2*sin(2*PI*550*t)|0.2*sin(2*PI*660*t):s=48000:d=2:c=5.1",
    ["-c:a", "aac", "-b:a", "320k"], "canais51.aac")
run(["ffmpeg", "-y", "-hide_banner", "-loglevel", "error", "-i", os.path.join(aacdir, "canais51.aac"), "-af",
     "pan=stereo|c0=0.41421356*FL+0.29289322*FC+0.29289322*BL|c1=0.41421356*FR+0.29289322*FC+0.29289322*BR", "-f", "s16le", os.path.join(aacdir, "canais51.aac.s16")])

def aac_synthetic(path):
    """ADTS montado bit a bit: pulsos (inclusive dois no mesmo coeficiente), escapes de 0 a 8
    prefixos (ate 8191), livros 3, 5 e 11, deltas de fator de escala e janela seno/KBD alternada.
    O codificador do ffmpeg nunca emite pulsos; este vetor cobre esse caminho."""
    import re
    src = open(os.path.join(HERE, "..", "kernel", "audio", "aac_tables.hpp")).read()
    def tab(name):
        m = re.search(r"%s\[\d+\] = \{([^}]*)\}" % name, src)
        return [int(x, 0) for x in m.group(1).replace("\n", " ").split(",") if x.strip()]
    B11, C11, B5, C5, B3, C3, SFB, SFC = (tab(n) for n in ("BITS11", "CODES11", "BITS5", "CODES5", "BITS3", "CODES3", "SF_BITS", "SF_CODES"))
    class BW:
        def __init__(s): s.b = []
        def put(s, v, n): s.b.extend((v >> (n - 1 - i)) & 1 for i in range(n))
        def data(s):
            b = s.b + [0] * (-len(s.b) % 8)
            return bytes(int("".join(map(str, b[i:i + 8])), 2) for i in range(0, len(b), 8))
    def esc(w, v):
        n = v.bit_length() - 5
        w.put((1 << (n + 1)) - 2, n + 1)
        w.put(v - (1 << (n + 4)), n + 4)
    def pair11(w, y, z):
        ay, az = min(abs(y), 16), min(abs(z), 16)
        w.put(C11[ay * 17 + az], B11[ay * 17 + az])
        if y: w.put(1 if y < 0 else 0, 1)
        if z: w.put(1 if z < 0 else 0, 1)
        if ay == 16: esc(w, abs(y))
        if az == 16: esc(w, abs(z))
    def frame(k):
        w = BW()
        w.put(0, 3); w.put(0, 4); w.put(140, 8)
        w.put(0, 1); w.put(0, 2); w.put(k & 1, 1); w.put(8, 6); w.put(0, 1)
        for cb, ln in ((11, 4), (5, 2), (3, 2)):
            w.put(cb, 4); w.put(ln, 5)
        for d in (0, 2, -3, 1, 0, -1, 4, 0):
            w.put(SFC[60 + d], SFB[60 + d])
        w.put(1, 1); w.put(3, 2); w.put(1, 6)
        for off, amp in ((1, 5), (2, 15), (0, 3), (9, 7)):
            w.put(off, 5); w.put(amp, 4)
        w.put(0, 1); w.put(0, 1)
        for y, z in ((20, -3), (0, 0), (1, 0), (0, -2), (7, 7), (16, 0), (300, -1), (0, 8191 if k % 3 == 0 else 33)):
            pair11(w, y, z)
        for y, z in ((4, -4), (0, 1), (-2, 3), (1, 1)):
            i = (y + 4) * 9 + (z + 4); w.put(C5[i], B5[i])
        for v in ((2, 0, -1, 1), (0, 0, 0, 0)):
            i = abs(v[0]) * 27 + abs(v[1]) * 9 + abs(v[2]) * 3 + abs(v[3]); w.put(C3[i], B3[i])
            for x in v:
                if x: w.put(1 if x < 0 else 0, 1)
        w.put(7, 3)
        return w.data()
    out = bytearray()
    for k in range(43):
        raw = frame(k)
        fl = len(raw) + 7
        out += bytes([0xFF, 0xF1, 0x50, 0x40 | (fl >> 11), (fl >> 3) & 0xFF, ((fl & 7) << 5) | 0x1F, 0xFC]) + raw
    write(path, bytes(out))
aac_synthetic(os.path.join(aacdir, "pulsos.aac"))
run(["ffmpeg", "-y", "-hide_banner", "-loglevel", "error", "-i", os.path.join(aacdir, "pulsos.aac"), "-f", "s16le", os.path.join(aacdir, "pulsos.aac.s16")])

# ------------------------------------------------------------------ compactados
arq = os.path.join(disk, "compactados")
os.makedirs(arq, exist_ok=True)
texto = ("GiraOS Elite descompacta DEFLATE nativo.\n" * 200).encode()
binario = bytes((i * 131 + (i >> 7)) & 0xFF for i in range(70000))
readme = "# Projeto\nArquivo **markdown** dentro do zip.\n- item 1\n- item 2\n".encode()
with zipfile.ZipFile(os.path.join(arq, "pacote.zip"), "w") as z:
    z.writestr(zipfile.ZipInfo("docs/"), b"")
    z.writestr("docs/LEIA-ME.md", readme, compress_type=zipfile.ZIP_DEFLATED)
    z.writestr("texto.txt", texto, compress_type=zipfile.ZIP_DEFLATED)
    z.writestr("dados.bin", binario, compress_type=zipfile.ZIP_DEFLATED)
    z.writestr("armazenado.txt", b"sem compressao (stored)\n", compress_type=zipfile.ZIP_STORED)
    z.writestr("vazio.txt", b"", compress_type=zipfile.ZIP_DEFLATED)
# zip com Huffman fixo (nivel 1 em bloco curto) e dinamico via CLI `zip`
work = os.path.join(OUT, "work")
shutil.rmtree(work, ignore_errors=True)
os.makedirs(work)
write(os.path.join(work, "curto.txt"), b"abc")
write(os.path.join(work, "longo.txt"), texto + binario[:5000])
with zipfile.ZipFile(os.path.join(arq, "cli.zip"), "w", zipfile.ZIP_DEFLATED, compresslevel=9) as zf:
    zf.write(os.path.join(work, "curto.txt"), "curto.txt")
    zf.write(os.path.join(work, "longo.txt"), "longo.txt")
write(os.path.join(arq, "texto.txt.gz"), gzip.compress(texto, 9))
with tarfile.open(os.path.join(arq, "fonte.tar"), "w", format=tarfile.USTAR_FORMAT) as t:
    for nm, data in [("fonte/main.c", b"int main(){return 0;}\n"), ("fonte/sub/notas.txt", b"tar ustar\n" * 30)]:
        ti = tarfile.TarInfo(nm); ti.size = len(data); ti.mode = 0o644
        t.addfile(ti, io.BytesIO(data))
    di = tarfile.TarInfo("fonte/vazia"); di.type = tarfile.DIRTYPE; t.addfile(di)
with tarfile.open(os.path.join(arq, "fonte.tar.gz"), "w:gz", format=tarfile.USTAR_FORMAT) as t:
    ti = tarfile.TarInfo("tgz/ola.txt"); data = b"ola de dentro do tar.gz\n"; ti.size = len(data)
    t.addfile(ti, io.BytesIO(data))

def crc32(b):
    return zlib.crc32(b) & 0xFFFFFFFF

def vint(n):
    out = bytearray()
    while True:
        b = n & 0x7F; n >>= 7
        out.append(b | (0x80 if n else 0))
        if not n:
            return bytes(out)

def rar5_header(htype, hflags, body, extra=b"", data_size=None):
    fields = vint(htype) + vint(hflags)
    if hflags & 0x01: fields += vint(len(extra))
    if hflags & 0x02: fields += vint(data_size)
    fields += body + extra
    hdr = vint(len(fields)) + fields
    return struct.pack("<I", crc32(hdr)) + hdr

def build_rar5(files):
    out = bytearray(b"Rar!\x1a\x07\x01\x00")
    out += rar5_header(1, 0, vint(0))
    for name, data, is_dir in files:
        nb = name.encode()
        if is_dir:
            body = vint(0x01) + vint(0) + vint(0x10) + vint(0) + vint(0) + vint(len(nb)) + nb
            out += rar5_header(2, 0, body)
        else:
            body = vint(0x04) + vint(len(data)) + vint(0x20) + struct.pack("<I", crc32(data)) + vint(0) + vint(0) + vint(len(nb)) + nb
            out += rar5_header(2, 0x02, body, data_size=len(data)) + data
    out += rar5_header(5, 0, vint(0))
    return bytes(out)

def rar4_block(htype, flags, body):
    size = 7 + len(body)
    tail = struct.pack("<BHH", htype, flags, size) + body
    return struct.pack("<H", crc32(tail) & 0xFFFF) + tail

def build_rar4(files):
    out = bytearray(b"Rar!\x1a\x07\x00")
    out += rar4_block(0x73, 0, b"\x00" * 6)
    for name, data, is_dir in files:
        nb = name.replace("/", "\\").encode()
        flags = 0x8000 | (0xE0 if is_dir else 0)
        body = struct.pack("<IIBIIBBHI", len(data), len(data), 2, crc32(data), 0x5A000000, 20, 0x30, len(nb), 0x10 if is_dir else 0x20) + nb
        out += rar4_block(0x74, flags, body) + data
    out += rar4_block(0x7B, 0x4000, b"")
    return bytes(out)

rar_files = [("rar/pasta", b"", True), ("rar/pasta/ola.txt", b"Ola de dentro do RAR!\n", False), ("rar/dados.bin", binario[:4096], False)]
write(os.path.join(arq, "armazenado5.rar"), build_rar5(rar_files))
write(os.path.join(arq, "armazenado4.rar"), build_rar4(rar_files))

# ------------------------------------------------------------------ imagens FAT
def lfn_entries(name, short11):
    csum = 0
    for c in short11:
        csum = (((csum & 1) << 7) + (csum >> 1) + c) & 0xFF
    u = name.encode("utf-16-le")
    chars = [u[i:i + 2] for i in range(0, len(u), 2)] + [b"\x00\x00"]
    while len(chars) % 13: chars.append(b"\xff\xff")
    parts = [chars[i:i + 13] for i in range(0, len(chars), 13)]
    ents = []
    for seq, part in enumerate(parts, 1):
        e = bytearray(32)
        e[0] = seq | (0x40 if seq == len(parts) else 0)
        flat = b"".join(part)
        e[1:11] = flat[0:10]; e[11] = 0x0F; e[13] = csum; e[14:26] = flat[10:22]; e[28:32] = flat[22:26]
        ents.append(bytes(e))
    return list(reversed(ents))

def build_fat(bits, tree, label=b"GIRADISK   "):
    bps, spc = 512, 1
    total = 8192 if bits == 16 else 70000
    reserved = 32 if bits == 32 else 4
    nfats = 2
    root_ents = 0 if bits == 32 else 512
    clusters_est = total
    fatsz = ((clusters_est * (4 if bits == 32 else 2)) + bps - 1) // bps
    root_secs = root_ents * 32 // bps
    data_start = reserved + nfats * fatsz + root_secs
    img = bytearray(total * bps)
    fat = {}
    next_free = [3 if bits == 32 else 2]
    def alloc_chain(nbytes):
        n = max(1, (nbytes + bps * spc - 1) // (bps * spc))
        first = next_free[0]
        for i in range(n):
            c = first + i
            fat[c] = (c + 1) if i < n - 1 else 0xFFFFFFF
        next_free[0] += n
        return first
    def coff(c): return (data_start + (c - 2) * spc) * bps
    counter = [0]
    def short_name(name):
        counter[0] += 1
        base = "".join(ch for ch in name.upper().split(".")[0] if ch.isascii() and ch.isalnum())[:6] or "F"
        ext = "".join(ch for ch in (name.upper().split(".")[1] if "." in name else "") if ch.isascii() and ch.isalnum())[:3]
        return (base + "~" + str(counter[0] % 10)).ljust(8)[:8].encode() + ext.ljust(3).encode()
    def make_dir(entries, self_c, parent_c):
        raw = bytearray()
        if self_c:
            raw += b".          " + bytes([0x10]) + b"\0" * 8 + struct.pack("<H", (self_c >> 16)) + b"\0" * 4 + struct.pack("<HI", self_c & 0xFFFF, 0)
            raw += b"..         " + bytes([0x10]) + b"\0" * 8 + struct.pack("<H", (parent_c >> 16)) + b"\0" * 4 + struct.pack("<HI", parent_c & 0xFFFF, 0)
        for name, val in entries:
            sn = short_name(name)
            if isinstance(val, dict):
                c = alloc_chain(32 * (len(val) * 4 + 4))
                content = make_dir(list(val.items()), c, self_c)
                img[coff(c):coff(c) + len(content)] = content
                attr, first, size = 0x10, c, 0
            else:
                first = alloc_chain(len(val)) if val else 0
                if val: img[coff(first):coff(first) + len(val)] = val
                attr, size = 0x20, len(val)
            for e in lfn_entries(name, sn): raw += e
            raw += sn + bytes([attr, 0]) + b"\0" * 7 + struct.pack("<H", first >> 16) + b"\0" * 4 + struct.pack("<HI", first & 0xFFFF, size)
        return raw
    if bits == 32:
        fat[2] = 0xFFFFFFF
        root = make_dir(list(tree.items()), 0, 0)
        img[coff(2):coff(2) + len(root)] = root
    else:
        root = make_dir(list(tree.items()), 0, 0)
        off = (reserved + nfats * fatsz) * bps
        img[off:off + len(root)] = root
    bs = bytearray(512)
    bs[0:3] = b"\xEB\x58\x90"; bs[3:11] = b"GIRAOS  "
    struct.pack_into("<HBHBHHBHHHII", bs, 11, bps, spc, reserved, nfats, root_ents, 0 if total > 65535 else total, 0xF8,
                     0 if bits == 32 else fatsz, 63, 255, 0, total if total > 65535 else 0)
    if bits == 32:
        struct.pack_into("<IHHI", bs, 36, fatsz, 0, 0, 2)
        bs[71:82] = label; bs[82:90] = b"FAT32   "
    else:
        bs[43:54] = label; bs[54:62] = b"FAT16   "
    bs[510:512] = b"\x55\xAA"
    img[0:512] = bs
    entsz = 4 if bits == 32 else 2
    for f in range(nfats):
        base = (reserved + f * fatsz) * bps
        struct.pack_into("<I" if bits == 32 else "<H", img, base, 0x0FFFFFF8 if bits == 32 else 0xFFF8)
        struct.pack_into("<I" if bits == 32 else "<H", img, base + entsz, 0x0FFFFFFF if bits == 32 else 0xFFFF)
        for c, v in fat.items():
            vv = v if bits == 32 else (0xFFFF if v == 0xFFFFFFF else v)
            struct.pack_into("<I" if bits == 32 else "<H", img, base + c * entsz, vv)
    return bytes(img)

fat_tree = {"Leia-me do Disco.txt": b"Imagem FAT montada pelo leitor nativo.\n",
            "Documentos": {"Relatório Técnico.md": "# Relatório\nTexto com acentuação.\n".encode(),
                           "Planilha.csv": b"a,b,c\n1,2,3\n"},
            "grande.bin": binario[:20000]}
imgs = os.path.join(disk, "imagens")
os.makedirs(imgs, exist_ok=True)
write(os.path.join(imgs, "volume_fat32.img"), build_fat(32, fat_tree))
write(os.path.join(imgs, "volume_fat16.img"), build_fat(16, fat_tree))

# ------------------------------------------------------------------ DEX / APK
def uleb(n):
    out = bytearray()
    while True:
        b = n & 0x7F; n >>= 7
        out.append(b | (0x80 if n else 0))
        if not n: return bytes(out)

def build_dex():
    strings = sorted(set([
        "<init>", "GiraOS", "I", "II", "LMain;", "Landroid/util/Log;", "Ljava/io/PrintStream;", "Ljava/lang/Object;",
        "Ljava/lang/String;", "Ljava/lang/StringBuilder;", "Ljava/lang/System;", "Log via android.util.Log",
        "Ola do Android (DEX)!", "V", "VI", "VL", "[Ljava/lang/String;", "append", "fib", "i", "ILL", "LL", "LI", "L",
        "main", "out", "println", "soma 1..100=", "toString", "Main.java"]))
    S = {s: i for i, s in enumerate(strings)}
    types = sorted(["I", "LMain;", "Landroid/util/Log;", "Ljava/io/PrintStream;", "Ljava/lang/Object;", "Ljava/lang/String;",
                    "Ljava/lang/StringBuilder;", "Ljava/lang/System;", "V", "[Ljava/lang/String;"], key=lambda t: S[t])
    T = {t: i for i, t in enumerate(types)}
    protos = [("I", "I", ["I"]), ("ILL", "I", ["Ljava/lang/String;", "Ljava/lang/String;"]),
              ("L", "Ljava/lang/String;", []), ("LI", "Ljava/lang/StringBuilder;", ["I"]),
              ("LL", "Ljava/lang/StringBuilder;", ["Ljava/lang/String;"]), ("V", "V", []), ("VI", "V", ["I"]),
              ("VL", "V", ["Ljava/lang/String;"]), ("VL", "V", ["[Ljava/lang/String;"])]
    P = {i: p for i, p in enumerate(protos)}
    fields = [("Ljava/lang/System;", "Ljava/io/PrintStream;", "out")]
    methods = [("LMain;", 0, "fib"), ("LMain;", 8, "main"), ("Landroid/util/Log;", 1, "i"),
               ("Ljava/io/PrintStream;", 6, "println"), ("Ljava/io/PrintStream;", 7, "println"),
               ("Ljava/lang/StringBuilder;", 5, "<init>"), ("Ljava/lang/StringBuilder;", 3, "append"),
               ("Ljava/lang/StringBuilder;", 4, "append"), ("Ljava/lang/StringBuilder;", 2, "toString")]
    M = {(c, n, p): i for i, (c, p, n) in enumerate(methods)}
    def m(c, n, p): return M[(c, n, p)]
    def ins(*words): return b"".join(struct.pack("<H", w & 0xFFFF) for w in words)
    def op(o, aa): return (aa << 8) | o
    def f35(o, args, idx):
        a = len(args); regs = args + [0] * (5 - a)
        return ins((a << 12) | (0 << 8) | o, idx, regs[0] | (regs[1] << 4) | (regs[2] << 8) | (regs[3] << 12))
    fib = (ins(0x12 | (0 << 8) | (2 << 12)) +                 # const/4 v0, 2
           ins(op(0x35, (0 << 4) | 2), 3) +                     # if-ge p0(v2), v0, +3
           ins(op(0x0f, 2)) +                                   # return v2
           ins(op(0xd8, 0), (0xFF << 8) | 2) +                  # add-int/lit8 v0, v2, -1
           f35(0x71, [0], m("LMain;", "fib", 0)) +
           ins(op(0x0a, 0)) +                                   # move-result v0
           ins(op(0xd8, 1), (0xFE << 8) | 2) +                  # add-int/lit8 v1, v2, -2
           f35(0x71, [1], m("LMain;", "fib", 0)) +
           ins(op(0x0a, 1)) +
           ins(0xb0 | (0 << 8) | (1 << 12)) +                   # add-int/2addr v0, v1
           ins(op(0x0f, 0)))
    main = bytearray()
    main += ins(op(0x62, 0), 0)                                                  # sget-object v0, System.out
    main += ins(op(0x1a, 1), S["Ola do Android (DEX)!"])                         # const-string v1
    main += f35(0x6e, [0, 1], m("Ljava/io/PrintStream;", "println", 7))
    main += ins(0x12 | (2 << 8) | (0 << 12))                                     # const/4 v2, 0
    main += ins(0x12 | (3 << 8) | (1 << 12))                                     # const/4 v3, 1
    main += ins(op(0x13, 4), 100)                                                # const/16 v4, 100
    loop_at = len(main) // 2
    main += ins(op(0x36, (4 << 4) | 3), 6)                                       # if-gt v3, v4, +6 (sai do laco)
    main += ins(0xb0 | (2 << 8) | (3 << 12))                                     # add-int/2addr v2, v3
    main += ins(op(0xd8, 3), (1 << 8) | 3)                                       # add-int/lit8 v3, v3, 1
    cur = len(main) // 2
    main += ins(op(0x28, (loop_at - cur) & 0xFF))                                # goto loop
    main += ins(op(0x22, 8), T["Ljava/lang/StringBuilder;"])                     # new-instance v8
    main += f35(0x70, [8], m("Ljava/lang/StringBuilder;", "<init>", 5))
    main += ins(op(0x1a, 9), S["soma 1..100="])
    main += f35(0x6e, [8, 9], m("Ljava/lang/StringBuilder;", "append", 4))
    main += ins(op(0x0c, 8))
    main += f35(0x6e, [8, 2], m("Ljava/lang/StringBuilder;", "append", 3))
    main += ins(op(0x0c, 8))
    main += f35(0x6e, [8], m("Ljava/lang/StringBuilder;", "toString", 2))
    main += ins(op(0x0c, 9))
    main += f35(0x6e, [0, 9], m("Ljava/io/PrintStream;", "println", 7))
    main += ins(op(0x13, 5), 20)                                                 # const/16 v5, 20
    main += f35(0x71, [5], m("LMain;", "fib", 0))
    main += ins(op(0x0a, 5))
    main += f35(0x6e, [0, 5], m("Ljava/io/PrintStream;", "println", 6))
    main += ins(op(0x1a, 6), S["GiraOS"])
    main += ins(op(0x1a, 7), S["Log via android.util.Log"])
    main += f35(0x71, [6, 7], m("Landroid/util/Log;", "i", 1))
    main += ins(0x0e)                                                            # return-void
    # layout
    hdr_size = 0x70
    off = hdr_size
    sid_off = off; off += 4 * len(strings)
    tid_off = off; off += 4 * len(types)
    pid_off = off; off += 12 * len(protos)
    fid_off = off; off += 8 * len(fields)
    mid_off = off; off += 8 * len(methods)
    cd_off = off; off += 32
    data_off = off
    data = bytearray()
    def place(blob, align=1):
        nonlocal data
        while (data_off + len(data)) % align: data += b"\0"
        o = data_off + len(data); data += blob; return o
    code_fib = place(struct.pack("<HHHHII", 3, 1, 1, 0, 0, len(fib) // 2) + fib, 4)
    code_main = place(struct.pack("<HHHHII", 11, 1, 2, 0, 0, len(main) // 2) + bytes(main), 4)
    plist = {}
    for i, (_, _, params) in P.items():
        if params:
            plist[i] = place(struct.pack("<I", len(params)) + b"".join(struct.pack("<H", T[p]) for p in params), 4)
    sdata = [place(uleb(len(s)) + s.encode() + b"\0") for s in strings]
    cdata = place(uleb(0) + uleb(0) + uleb(2) + uleb(0) +
                  uleb(m("LMain;", "fib", 0)) + uleb(0x0009) + uleb(code_fib) +
                  uleb(m("LMain;", "main", 8) - m("LMain;", "fib", 0)) + uleb(0x0009) + uleb(code_main))
    body = bytearray()
    for o in sdata: body += struct.pack("<I", o)
    for t in types: body += struct.pack("<I", S[t])
    for i, (shorty, ret, params) in P.items(): body += struct.pack("<III", S[shorty], T[ret], plist.get(i, 0))
    for c, ty, n in fields: body += struct.pack("<HHI", T[c], T[ty], S[n])
    for c, p, n in methods: body += struct.pack("<HHI", T[c], p, S[n])
    body += struct.pack("<IIIIIIII", T["LMain;"], 1, T["Ljava/lang/Object;"], 0, S["Main.java"], 0, cdata, 0)
    file_size = hdr_size + len(body) + len(data)
    h = bytearray(hdr_size)
    h[0:8] = b"dex\n035\0"
    struct.pack_into("<IIIIIIIIIIIIIIIIIIII", h, 32, file_size, hdr_size, 0x12345678, 0, 0, 0,
                     len(strings), sid_off, len(types), tid_off, len(protos), pid_off, len(fields), fid_off,
                     len(methods), mid_off, 1, cd_off, len(data), data_off)
    full = bytearray(h + body + data)
    full[12:32] = hashlib.sha1(full[32:]).digest()
    struct.pack_into("<I", full, 8, zlib.adler32(bytes(full[12:])) & 0xFFFFFFFF)
    return bytes(full)

dex = build_dex()
apps = os.path.join(disk, "apps")
os.makedirs(apps, exist_ok=True)
write(os.path.join(apps, "classes.dex"), dex)
def axml(strings):
    pool = b""
    offs = []
    for s in strings:
        offs.append(len(pool)); u = s.encode("utf-16-le"); pool += struct.pack("<H", len(s)) + u + b"\0\0"
    while len(pool) % 4: pool += b"\0"
    hdr_sz = 28
    chunk = struct.pack("<HHIIIIII", 0x0001, hdr_sz, hdr_sz + 4 * len(strings) + len(pool), len(strings), 0, 0,
                        hdr_sz + 4 * len(strings), 0) + b"".join(struct.pack("<I", o) for o in offs) + pool
    return struct.pack("<HHI", 0x0003, 8, 8 + len(chunk)) + chunk
with zipfile.ZipFile(os.path.join(apps, "demo.apk"), "w") as z:
    z.writestr("AndroidManifest.xml", axml(["manifest", "package", "com.giraos.demo", "versionName", "1.0"]), compress_type=zipfile.ZIP_DEFLATED)
    z.writestr("classes.dex", dex, compress_type=zipfile.ZIP_DEFLATED)
    z.writestr("res/values/strings.xml", b"<resources/>", compress_type=zipfile.ZIP_DEFLATED)

# ------------------------------------------------------------------ binarios nativos (clang/lld)
bins = os.path.join(disk, "binarios")
os.makedirs(bins, exist_ok=True)
gsrc = os.path.join(HERE, "guests", "guest.c")
wsrc = os.path.join(HERE, "guests", "guest_win.c")
F = ["-O1", "-nostdlib", "-ffreestanding", "-fno-builtin", "-fno-stack-protector", "-fno-pic", "-Wno-unused-command-line-argument"]
run(["clang", "-target", "x86_64-linux-gnu"] + F + ["-mno-sse", "-static", "-fuse-ld=lld", "-Wl,-e,_start",
     "-DGUEST_LINUX_X86", '-DTARGET_NAME="Linux x86_64"', gsrc, "-o", os.path.join(bins, "linux_x86_64.elf")])
run(["clang", "-target", "aarch64-linux-gnu"] + F + ["-mgeneral-regs-only", "-static", "-fuse-ld=lld", "-Wl,-e,_start",
     "-DGUEST_LINUX_A64", '-DTARGET_NAME="Linux ARM64"', gsrc, "-o", os.path.join(bins, "linux_arm64.elf")])
for arch, macro, tname, extra in [("x86_64", "GUEST_DARWIN_X86", "macOS x86_64", ["-mno-sse"]),
                                  ("arm64", "GUEST_DARWIN_A64", "macOS ARM64", ["-mgeneral-regs-only"])]:
    obj = os.path.join(work, "mac_%s.o" % arch)
    run(["clang", "-target", "%s-apple-macos11" % arch] + F + extra + ["-c", "-D" + macro, '-DTARGET_NAME="%s"' % tname, gsrc, "-o", obj])
    run(["ld64.lld-18", "-arch", arch, "-platform_version", "macos", "11.0", "11.0", "-e", "__start", "-o",
         os.path.join(bins, "macos_%s.macho" % arch), obj])
for lib, exports in [("kernel32", ["GetStdHandle", "WriteFile", "ExitProcess"]), ("msvcrt", ["puts", "printf"]), ("user32", ["MessageBoxA"])]:
    d = os.path.join(work, lib + ".def")
    write(d, ("LIBRARY %s.dll\nEXPORTS\n" % lib + "\n".join(exports) + "\n").encode())
    run(["llvm-dlltool", "-d", d, "-l", os.path.join(work, lib + ".lib"), "-m", "i386:x86-64"])
wobj = os.path.join(work, "guest_win.obj")
run(["clang", "-target", "x86_64-windows-msvc", "-O1", "-ffreestanding", "-fno-builtin", "-fno-stack-protector", "-mno-sse", "-c", wsrc, "-o", wobj])
run(["lld-link", "/subsystem:console", "/entry:start", "/nodefaultlib", "/out:" + os.path.join(bins, "windows_x64.exe"), wobj,
     os.path.join(work, "kernel32.lib"), os.path.join(work, "msvcrt.lib"), os.path.join(work, "user32.lib")])
for f in os.listdir(bins):
    if f.endswith(".pdb"): os.remove(os.path.join(bins, f))

# ------------------------------------------------------------------ repositorios de exemplo
repos = os.path.join(disk, "repos")
shutil.copytree(os.path.join(HERE, "repos"), repos, ignore=shutil.ignore_patterns("__pycache__", "*.pyc"))

# saidas de referencia produzidas pelos interpretadores/compiladores reais
# (CPython, Node.js, gcc/g++, /bin/sh) para comparar com o GiraForge
refdir = os.path.join(OUT, "ref")
def ref_run(name, argv, cwd):
    p = subprocess.run(argv, cwd=cwd, capture_output=True, text=True, env=dict(os.environ, PYTHONDONTWRITEBYTECODE="1"))
    with open(os.path.join(refdir, "repo_" + name + ".out"), "w") as f:
        f.write(p.stdout)
    with open(os.path.join(refdir, "repo_" + name + ".rc"), "w") as f:
        f.write(str(p.returncode))
src = os.path.join(HERE, "repos")
ref_run("py_calc", ["python3", "main.py"], os.path.join(src, "py_calc"))
ref_run("py_torture", ["python3", "main.py"], os.path.join(src, "py_torture"))
ref_run("js_app", ["node", "index.js"], os.path.join(src, "js_app"))
ref_run("js_torture", ["node", "index.js"], os.path.join(src, "js_torture"))
shutil.rmtree("/tmp/saida_sh", ignore_errors=True)
ref_run("sh_tools", ["sh", "build.sh"], os.path.join(src, "sh_tools"))
shutil.rmtree("/tmp/saida_sh", ignore_errors=True)
work2 = tempfile.mkdtemp()
run(["gcc", "-w", "-O0", "-o", os.path.join(work2, "calc"), os.path.join(src, "c_app", "main.c"), os.path.join(src, "c_app", "mathx.c")])
ref_run("c_app", [os.path.join(work2, "calc")], work2)
run(["gcc", "-w", "-O0", "-o", os.path.join(work2, "tortura"), os.path.join(src, "c_torture", "tort.c")])
ref_run("c_torture", [os.path.join(work2, "tortura")], work2)
run(["g++", "-w", "-O0", "-o", os.path.join(work2, "conta"), os.path.join(src, "c_torture", "conta.cpp")])
ref_run("conta_cpp", [os.path.join(work2, "conta")], work2)
shutil.rmtree(work2, ignore_errors=True)

# documento Markdown rico para o visualizador
docs = os.path.join(disk, "docs")
os.makedirs(docs, exist_ok=True)
with open(os.path.join(docs, "GUIA.md"), "w") as f:
    f.write("""# Guia do GiraOS Elite 0.4.1

Bem-vindo ao **GiraOS Elite**: um sistema *bare-metal* em C++20 com `GiraForge`,
GiraAudio e GiraCompat. Veja tambem o [repositorio](https://exemplo.invalid/giraos).

## Recursos

- Explorador com reconhecimento por **bytes magicos**
- Player com WAV, FLAC, MP3 e Ogg Vorbis
  - fila, busca e espectro em tempo real
- IDE GiraStudio com seis perfis
1. Abra uma pasta de projeto
2. Pressione `F5` para compilar e executar

> Dica: o comando `gira build` instala o app em /apps.

---

### Exemplo de codigo

```c
int main(void) {
    printf("ola do GiraForge\\n");
    return 0;
}
```

Texto final com __negrito__ e um `codigo inline` no meio.
""")
shutil.rmtree(work, ignore_errors=True)

# imagens e site HTML (GiraOS 1.0): tests/media_fixtures.py
import importlib.util as _ilu
_spec = _ilu.spec_from_file_location("media_fixtures", os.path.join(os.path.dirname(os.path.abspath(__file__)), "media_fixtures.py"))
_mf = _ilu.module_from_spec(_spec); _spec.loader.exec_module(_mf)
_mf.make(disk)

# indice do volume (o simulador le cada arquivo e monta a tabela DiskEntry,
# exatamente como o carregador UEFI faz com EFI_SIMPLE_FILE_SYSTEM_PROTOCOL)
# ------------------------------------------------------------------ PKI de teste do TLS (biblioteca 'cryptography')
# Cadeias reais assinadas por uma implementacao independente (OpenSSL por baixo),
# usadas para validar o X.509/ECDSA/RSA do GiraOS e o servidor TLS de teste.
def make_tls_fixtures(base, disk_dir):
    import datetime
    from cryptography import x509
    from cryptography.x509.oid import NameOID, ExtendedKeyUsageOID
    from cryptography.hazmat.primitives import hashes, serialization
    from cryptography.hazmat.primitives.asymmetric import ec, rsa, padding
    os.makedirs(base, exist_ok=True)
    D = lambda y, m, d: datetime.datetime(y, m, d, tzinfo=datetime.timezone.utc)
    def name(cn): return x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, cn), x509.NameAttribute(NameOID.ORGANIZATION_NAME, "GiraOS Testes")])
    def cert(subject_cn, key, issuer_cn, issuer_key, alg, ca=False, pathlen=None, sans=None, ips=None, eku=None,
             nb=D(2025, 1, 1), na=D(2030, 1, 1), ku=True):
        b = (x509.CertificateBuilder().subject_name(name(subject_cn)).issuer_name(name(issuer_cn)).public_key(key.public_key())
             .serial_number(x509.random_serial_number()).not_valid_before(nb).not_valid_after(na)
             .add_extension(x509.BasicConstraints(ca=ca, path_length=pathlen if ca else None), critical=True))
        if ku:
            b = b.add_extension(x509.KeyUsage(digital_signature=not ca, content_commitment=False, key_encipherment=False, data_encipherment=False,
                                              key_agreement=False, key_cert_sign=ca, crl_sign=ca, encipher_only=False, decipher_only=False), critical=True)
        alt = [x509.DNSName(n) for n in (sans or [])]
        import ipaddress
        alt += [x509.IPAddress(ipaddress.ip_address(a)) for a in (ips or [])]
        if alt: b = b.add_extension(x509.SubjectAlternativeName(alt), critical=False)
        if eku: b = b.add_extension(x509.ExtendedKeyUsage(eku), critical=False)
        return b.sign(issuer_key, alg)
    def save(n, c=None, key=None, chain=None):
        if c is not None:
            write(os.path.join(base, n + ".der"), c.public_bytes(serialization.Encoding.DER))
        if key is not None:
            write(os.path.join(base, n + ".key"), key.private_bytes(serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8, serialization.NoEncryption()))
        if chain is not None:
            write(os.path.join(base, n + ".chain.pem"), b"".join(x.public_bytes(serialization.Encoding.PEM) for x in chain))
    HOST = "servidor.giraos.test"
    srv = [ExtendedKeyUsageOID.SERVER_AUTH]
    root_ec_k = ec.generate_private_key(ec.SECP384R1())
    root_ec = cert("GiraOS Teste Raiz ECDSA", root_ec_k, "GiraOS Teste Raiz ECDSA", root_ec_k, hashes.SHA384(), ca=True, pathlen=1)
    inter_k = ec.generate_private_key(ec.SECP256R1())
    inter = cert("GiraOS Teste Intermediaria", inter_k, "GiraOS Teste Raiz ECDSA", root_ec_k, hashes.SHA384(), ca=True, pathlen=0)
    leaf_k = ec.generate_private_key(ec.SECP256R1())
    leaf = cert(HOST, leaf_k, "GiraOS Teste Intermediaria", inter_k, hashes.SHA256(), sans=[HOST], eku=srv)
    save("raiz_ec", root_ec); save("inter_ec", inter); save("folha_ec", leaf, leaf_k, [leaf, inter])
    root_rsa_k = rsa.generate_private_key(65537, 4096)
    root_rsa = cert("GiraOS Teste Raiz RSA", root_rsa_k, "GiraOS Teste Raiz RSA", root_rsa_k, hashes.SHA256(), ca=True)
    leaf_rsa_k = rsa.generate_private_key(65537, 2048)
    leaf_rsa = cert(HOST, leaf_rsa_k, "GiraOS Teste Raiz RSA", root_rsa_k, hashes.SHA256(), sans=[HOST], ips=["198.51.100.10"], eku=srv)
    save("raiz_rsa", root_rsa); save("folha_rsa", leaf_rsa, leaf_rsa_k, [leaf_rsa])
    # folha para o teste no QEMU: o convidado chega ao hospedeiro pelo IP 10.0.2.2 (rede "user")
    qk = ec.generate_private_key(ec.SECP256R1())
    ql = cert("10.0.2.2", qk, "GiraOS Teste Intermediaria", inter_k, hashes.SHA256(), ips=["10.0.2.2"], eku=srv)
    save("folha_qemu", ql, qk, [ql, inter])
    k = ec.generate_private_key(ec.SECP256R1())
    save("expirado", cert(HOST, k, "GiraOS Teste Intermediaria", inter_k, hashes.SHA256(), sans=[HOST], eku=srv, nb=D(2024, 1, 1), na=D(2026, 1, 1)), k,
         [cert(HOST, k, "GiraOS Teste Intermediaria", inter_k, hashes.SHA256(), sans=[HOST], eku=srv, nb=D(2024, 1, 1), na=D(2026, 1, 1)), inter])
    k = ec.generate_private_key(ec.SECP256R1())
    c = cert("outro.test", k, "GiraOS Teste Intermediaria", inter_k, hashes.SHA256(), sans=["outro.test", "*.outro.test"], eku=srv)
    save("outro_nome", c, k, [c, inter])
    k = ec.generate_private_key(ec.SECP256R1())
    c = cert(HOST, k, HOST, k, hashes.SHA256(), sans=[HOST], eku=srv)
    save("autoassinado", c, k, [c])
    nk = ec.generate_private_key(ec.SECP256R1())
    notca = cert("Falsa Autoridade", nk, "GiraOS Teste Raiz ECDSA", root_ec_k, hashes.SHA384(), ca=False, ku=False)
    k = ec.generate_private_key(ec.SECP256R1())
    c = cert(HOST, k, "Falsa Autoridade", nk, hashes.SHA256(), sans=[HOST], eku=srv)
    save("sem_ca", c, k, [c, notca])
    save("falsa_ac", notca)
    k = ec.generate_private_key(ec.SECP256R1())
    c = cert(HOST, k, "GiraOS Teste Intermediaria", inter_k, hashes.SHA256(), sans=[HOST], eku=[ExtendedKeyUsageOID.CLIENT_AUTH])
    save("so_cliente", c, k, [c, inter])
    k = ec.generate_private_key(ec.SECP256R1())
    save("curinga", cert("*.giraos.test", k, "GiraOS Teste Intermediaria", inter_k, hashes.SHA256(), sans=["*.giraos.test"], eku=srv))
    # vetores de assinatura (mensagem fixa)
    msg = b"GiraOS: assinatura de teste"
    v = {"msg": msg}
    for nm, curve, h in (("ec256", ec.SECP256R1(), hashes.SHA256()), ("ec384", ec.SECP384R1(), hashes.SHA384())):
        kk = ec.generate_private_key(curve)
        v[nm + "_pub"] = kk.public_key().public_bytes(serialization.Encoding.X962, serialization.PublicFormat.UncompressedPoint)
        v[nm + "_sig"] = kk.sign(msg, ec.ECDSA(h))
    for bits, h, hn in ((2048, hashes.SHA256(), "sha256"), (4096, hashes.SHA384(), "sha384"), (3072, hashes.SHA512(), "sha512")):
        kk = rsa.generate_private_key(65537, bits)
        pn = kk.public_key().public_numbers()
        tag = "rsa%d_%s" % (bits, hn)
        v[tag + "_n"] = pn.n.to_bytes((bits + 7) // 8, "big")
        v[tag + "_e"] = pn.e.to_bytes(3, "big")
        v[tag + "_pkcs1"] = kk.sign(msg, padding.PKCS1v15(), h)
        v[tag + "_pss"] = kk.sign(msg, padding.PSS(mgf=padding.MGF1(h), salt_length=h.digest_size), h)
    write(os.path.join(base, "vetores.txt"), "".join("%s %s\n" % (kk, vv.hex()) for kk, vv in v.items()).encode())
    # raiz ECDSA de teste importada pelo kernel do simulador (recurso /disco/certificados)
    os.makedirs(os.path.join(disk_dir, "certificados"), exist_ok=True)
    write(os.path.join(disk_dir, "certificados", "raiz_teste_ec.der"), root_ec.public_bytes(serialization.Encoding.DER))
make_tls_fixtures(os.path.join(OUT, "tls"), disk)
with open(os.path.join(OUT, "disk.lst"), "w") as lst:
    for root, dirs, files in os.walk(disk):
        dirs.sort(); files.sort()
        rel = os.path.relpath(root, disk)
        if rel != ".":
            lst.write(rel.replace(os.sep, "/") + "/\n")
        for f in files:
            r = os.path.relpath(os.path.join(root, f), disk).replace(os.sep, "/")
            lst.write(r + "\n")
# ------------------------------------------------------------------ imagem de cartao SD (tools/make_sd_image.py)
# Carga com conteudo conhecido para o teste cruzado: a imagem gerada pelo script
# precisa ser lida pelo driver FAT do proprio GiraOS (kernel/fat.hpp).
sd = os.path.join(OUT, "sd")
os.makedirs(os.path.join(sd, "fw", "overlays"), exist_ok=True)
write(os.path.join(sd, "fw", "config.txt"), b"arm_64bit=1\nenable_uart=1\n")
write(os.path.join(sd, "fw", "RPI_EFI.fd"), bytes((i * 7 + 3) & 255 for i in range(70000)))
write(os.path.join(sd, "fw", "overlays", "miniuart-bt.dtbo"), b"DTBO" * 300)
write(os.path.join(sd, "efi.bin"), b"MZ" + bytes((i * 13) & 255 for i in range(40000)))
run([sys.executable, os.path.join(HERE, "..", "tools", "make_sd_image.py"), "--firmware", os.path.join(sd, "fw"),
     "--efi", os.path.join(sd, "efi.bin"), "--size-mb", "36", "--out", os.path.join(sd, "giraos-rpi.img")])
run([sys.executable, os.path.join(HERE, "..", "tools", "make_sd_image.py"), "--verify", os.path.join(sd, "giraos-rpi.img")])
print("fixtures geradas em", OUT, "| comandos clang/lld pulados:", len(SKIPPED))

