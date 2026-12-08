#!/usr/bin/env python3
"""Gera uma imagem de cartao SD inicializavel do GiraOS para Raspberry Pi 3/4/5
(e qualquer placa ARM64 com firmware UEFI), sem depender de mtools/parted/root.

  tools/make_sd_image.py [--firmware PASTA] [--out giraos-rpi.img] [--size-mb 64]
                         [--efi build/arm64/EFI/BOOT/BOOTAA64.EFI] [--mode firmware]
  tools/make_sd_image.py --verify giraos-rpi.img      # confere contra o .sha256

Layout: MBR com uma particao FAT32 (tipo 0x0C, inicio em 1 MiB) contendo
  EFI/BOOT/BOOTAA64.EFI   o GiraOS
  giraos.cfg              modo=firmware (USB/toque pelo firmware, caminho do Pi)
  <arquivos de --firmware> RPI_EFI.fd, start4.elf, fixup4.dat, config.txt, *.dtb...

O Raspberry Pi NAO tem UEFI de fabrica: os arquivos de --firmware vem do projeto
pftf (github.com/pftf/RPi4 ou RPi3), que tem licenca propria e por isso nao sao
embarcados aqui. Sem --firmware a imagem serve para maquinas que ja tem UEFI.

Depois de gravar, o script rele a imagem com um leitor FAT independente do
gravador e compara o SHA-256 de cada arquivo (verificacao de integridade).
"""

def _gira_read(*a, **kw):
    with open(*a, **kw) as _rf:
        return _rf.read()

import argparse, hashlib, json, os, struct, sys

SEC = 512
PART_LBA = 2048


def sfn_of(name, used):
    """Nome curto 8.3 unico + se precisa de entradas de nome longo."""
    base, dot, ext = name.rpartition(".")
    if not dot: base, ext = name, ""
    ok = lambda s: all(c.isalnum() or c in "_-~$" for c in s)
    fits = len(base) <= 8 and len(ext) <= 3 and ok(base) and ok(ext) and base and name == name.upper()
    clean = lambda s: "".join(c for c in s.upper() if c.isalnum() or c in "_-")
    b, e = clean(base), clean(ext)[:3]
    if fits:
        short = (b.ljust(8) + e.ljust(3)).encode("ascii")
    else:
        n = 1
        while True:
            tail = "~%d" % n
            short = ((b[:8 - len(tail)] + tail).ljust(8) + e.ljust(3)).encode("ascii")
            if short not in used: break
            n += 1
    if short in used: raise SystemExit("nome duplicado: " + name)
    used.add(short)
    return short, not fits


def dir_entries(name, short, need_lfn, attr, cluster, size):
    out = b""
    if need_lfn:
        chk = 0
        for c in short: chk = (((chk & 1) << 7) + (chk >> 1) + c) & 0xFF
        u = name.encode("utf-16-le")
        units = [u[i:i + 2] for i in range(0, len(u), 2)] + [b"\x00\x00"]
        while len(units) % 13: units.append(b"\xff\xff")
        parts = [units[i:i + 13] for i in range(0, len(units), 13)]
        if len(units) - 1 == len(u) // 2 and len(u) // 2 % 13 == 0: pass
        for i in range(len(parts), 0, -1):
            p = parts[i - 1]
            seq = i | (0x40 if i == len(parts) else 0)
            out += bytes([seq]) + b"".join(p[0:5]) + bytes([0x0F, 0, chk]) + b"".join(p[5:11]) + b"\0\0" + b"".join(p[11:13])
    out += short + struct.pack("<BBBHHHHHHHI", attr, 0, 0, 0, 0x21, 0x21, cluster >> 16, 0, 0x21, cluster & 0xFFFF, size)
    return out


class Fat32:
    def __init__(self, total_sectors):
        self.total = total_sectors
        self.spc = 1 if total_sectors < 532480 else 8          # >= 65525 clusters para ser FAT32 valido
        self.reserved = 32
        fat = 1
        while True:                                            # tamanho da FAT ate convergir
            clusters = (self.total - self.reserved - 2 * fat) // self.spc
            need = -(-(clusters + 2) * 4 // SEC)
            if need <= fat: break
            fat = need
        self.fat_secs, self.clusters = fat, clusters
        if clusters < 65525: raise SystemExit("imagem pequena demais para FAT32 (minimo ~34 MiB)")
        self.fat = [0x0FFFFFF8, 0x0FFFFFFF]
        self.data = {}                                         # cluster -> bytes
        self.next = 2

    def alloc(self, blob):
        csz = self.spc * SEC
        n = max(1, -(-len(blob) // csz))
        if self.next + n - 2 > self.clusters: raise SystemExit("imagem cheia: aumente --size-mb")
        first = self.next
        for i in range(n):
            c = first + i
            self.fat.append(c + 1 if i < n - 1 else 0x0FFFFFFF)
            self.data[c] = blob[i * csz:(i + 1) * csz].ljust(csz, b"\0")
        self.next += n
        return first

    def add_dir(self, tree, parent_cluster, own_cluster_holder, is_root):
        """tree: {nome: bytes | dict}. Filhos primeiro, depois a propria pasta."""
        used, ents, fixups = set(), b"", []
        children = []
        for name in sorted(tree):
            node = tree[name]
            short, lfn = sfn_of(name, used)
            if isinstance(node, dict):
                children.append((name, short, lfn, node))
            else:
                c = self.alloc(node) if node else 0
                ents_piece = dir_entries(name, short, lfn, 0x20, c, len(node))
                children.append((name, short, lfn, ents_piece))
        # reserva os clusters desta pasta antes dos filhos-pasta (precisam do ".." certo)
        count = (0 if is_root else 2) + sum((len(c[3]) // 32) if isinstance(c[3], bytes) else 1 + (-(-(len(c[0]) + 1) // 13) if c[2] else 0) for c in children)
        me = self.alloc(b"\0" * (count * 32))
        if not is_root:
            ents += dir_entries(".", b".".ljust(11), False, 0x10, me, 0)
            ents += dir_entries("..", b"..".ljust(11), False, 0x10, parent_cluster, 0)
        for name, short, lfn, node in children:
            if isinstance(node, bytes): ents += node
            else:
                sub = self.add_dir(node, 0 if is_root else me, None, False)
                ents += dir_entries(name, short, lfn, 0x10, sub, 0)
        csz = self.spc * SEC
        blob = ents.ljust(-(-len(ents) // csz) * csz, b"\0")
        c, i = me, 0
        while True:
            self.data[c] = blob[i * csz:(i + 1) * csz]
            if self.fat[c] >= 0x0FFFFFF8: break
            c, i = self.fat[c], i + 1
        return me

    def image(self, tree, label):
        root = self.add_dir(tree, 0, None, True)
        free = self.clusters - (self.next - 2)
        bs = bytearray(SEC)
        bs[0:3] = b"\xEB\x58\x90"; bs[3:11] = b"GIRAOS  "
        struct.pack_into("<HBHBHHBHHHII", bs, 11, SEC, self.spc, self.reserved, 2, 0, 0, 0xF8, 0, 63, 255, PART_LBA, self.total)
        struct.pack_into("<IHHIHH", bs, 36, self.fat_secs, 0, 0, root, 1, 6)
        bs[64] = 0x80; bs[66] = 0x29
        struct.pack_into("<I", bs, 67, int(hashlib.sha256(label.encode()).hexdigest()[:8], 16))
        bs[71:82] = label.upper().ljust(11).encode()[:11]; bs[82:90] = b"FAT32   "; bs[510:512] = b"\x55\xAA"
        fsi = bytearray(SEC)
        struct.pack_into("<I", fsi, 0, 0x41615252); struct.pack_into("<III", fsi, 484, 0x61417272, free, self.next)
        fsi[510:512] = b"\x55\xAA"
        out = bytearray(self.total * SEC)
        for base in (0, 6):
            out[base * SEC:(base + 1) * SEC] = bs
            out[(base + 1) * SEC:(base + 2) * SEC] = fsi
        fatb = b"".join(struct.pack("<I", v) for v in self.fat)
        for k in range(2):
            off = (self.reserved + k * self.fat_secs) * SEC
            out[off:off + len(fatb)] = fatb
        d0 = (self.reserved + 2 * self.fat_secs) * SEC
        for c, blob in self.data.items():
            off = d0 + (c - 2) * self.spc * SEC
            out[off:off + len(blob)] = blob
        return bytes(out)


def read_image(img):
    """Leitor independente: MBR -> FAT32 -> {caminho: bytes}. Valida as estruturas."""
    if img[510:512] != b"\x55\xAA": raise ValueError("MBR sem assinatura 55AA")
    boot, ptype, lba, nsec = img[446], img[446 + 4], *struct.unpack_from("<II", img, 446 + 8)
    if ptype not in (0x0B, 0x0C) or boot != 0x80: raise ValueError("particao 1 nao e FAT32 ativa")
    if (lba + nsec) * SEC > len(img): raise ValueError("particao ultrapassa o fim da imagem")
    p = img[lba * SEC:(lba + nsec) * SEC]
    bps, spc, rsv, nf = struct.unpack_from("<HBHB", p, 11)
    fsz, root = struct.unpack_from("<I", p, 36)[0], struct.unpack_from("<I", p, 44)[0]
    if p[510:512] != b"\x55\xAA" or bps != SEC or p[82:87] != b"FAT32": raise ValueError("setor de boot FAT32 invalido")
    if p[6 * SEC:7 * SEC] != p[:SEC]: raise ValueError("copia do setor de boot difere")
    f1, f2 = p[rsv * SEC:(rsv + fsz) * SEC], p[(rsv + fsz) * SEC:(rsv + 2 * fsz) * SEC]
    if f1 != f2: raise ValueError("as duas FATs diferem")
    if (nsec - rsv - nf * fsz) // spc < 65525: raise ValueError("clusters insuficientes para FAT32")
    d0 = (rsv + nf * fsz) * SEC

    def chain(c):
        out, seen = b"", set()
        while 2 <= c < 0x0FFFFFF8:
            if c in seen: raise ValueError("cadeia de clusters em laco")
            seen.add(c)
            out += p[d0 + (c - 2) * spc * SEC:d0 + (c - 1) * spc * SEC]
            c = struct.unpack_from("<I", f1, c * 4)[0] & 0x0FFFFFFF
        return out

    files = {}
    def walk(c, prefix):
        d, lfn = chain(c), []
        for i in range(0, len(d), 32):
            e = d[i:i + 32]
            if e[0] == 0: break
            if e[0] == 0xE5: continue
            if e[11] == 0x0F:
                lfn.insert(0, e[1:11] + e[14:26] + e[28:32]); continue
            if lfn:
                name = b"".join(lfn).decode("utf-16-le").split("\0")[0]; lfn = []
            else:
                b, x = e[0:8].decode().rstrip(), e[8:11].decode().rstrip()
                name = b + ("." + x if x else "")
            if name in (".", ".."): continue
            cl = (struct.unpack_from("<H", e, 20)[0] << 16) | struct.unpack_from("<H", e, 26)[0]
            if e[11] & 0x10: walk(cl, prefix + name + "/")
            else: files[prefix + name] = chain(cl)[:struct.unpack_from("<I", e, 28)[0]]
    walk(root, "")
    return files


def load_tree(args):
    tree = {}
    def put(path, blob):
        d = tree
        parts = path.split("/")
        for x in parts[:-1]: d = d.setdefault(x, {})
        d[parts[-1]] = blob
    if args.firmware:
        for r, _, fs in os.walk(args.firmware):
            for f in fs:
                full = os.path.join(r, f)
                put(os.path.relpath(full, args.firmware).replace(os.sep, "/"), _gira_read(full, "rb"))
    put("EFI/BOOT/BOOTAA64.EFI", _gira_read(args.efi, "rb"))
    put("giraos.cfg", ("# GiraOS — gerado por tools/make_sd_image.py\nmodo=%s\n" % args.mode).encode())
    return tree


def flatten(tree, prefix=""):
    out = {}
    for k, v in tree.items():
        if isinstance(v, dict): out.update(flatten(v, prefix + k + "/"))
        else: out[prefix + k] = v
    return out


def verify(path):
    img = _gira_read(path, "rb")
    want = json.load(open(path + ".sha256.json"))
    if hashlib.sha256(img).hexdigest() != want["image_sha256"]: raise SystemExit("FALHA: SHA-256 da imagem difere do manifesto")
    got = {k: hashlib.sha256(v).hexdigest() for k, v in read_image(img).items()}
    if got != want["files"]: raise SystemExit("FALHA: arquivos dentro da imagem diferem do manifesto")
    print("OK: %s integra (%d arquivos, SHA-256 %s...)" % (path, len(got), want["image_sha256"][:16]))


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--verify"); ap.add_argument("--firmware"); ap.add_argument("--out", default="build/giraos-rpi.img")
    ap.add_argument("--efi", default="build/arm64/EFI/BOOT/BOOTAA64.EFI"); ap.add_argument("--size-mb", type=int, default=64)
    ap.add_argument("--mode", default="firmware", choices=["auto", "nativo", "firmware"])
    a = ap.parse_args()
    if a.verify: return verify(a.verify)
    if not os.path.isfile(a.efi): raise SystemExit("nao achei %s — rode ./build.sh antes" % a.efi)
    tree = load_tree(a)
    total = a.size_mb * 2048
    part = Fat32(total - PART_LBA).image(tree, "GIRAOS")
    mbr = bytearray(SEC)
    struct.pack_into("<I", mbr, 440, 0x47495241)
    mbr[446:462] = struct.pack("<BBBBBBBBII", 0x80, 0xFE, 0xFF, 0xFF, 0x0C, 0xFE, 0xFF, 0xFF, PART_LBA, total - PART_LBA)
    mbr[510:512] = b"\x55\xAA"
    img = bytes(mbr) + b"\0" * ((PART_LBA - 1) * SEC) + part
    os.makedirs(os.path.dirname(os.path.abspath(a.out)), exist_ok=True)
    with open(a.out, "wb") as _wf:
        _wf.write(img)
    flat = flatten(tree)
    back = read_image(_gira_read(a.out, "rb"))
    if back != flat: raise SystemExit("FALHA: a releitura da imagem nao bate com os arquivos de origem")
    json.dump({"image_sha256": hashlib.sha256(img).hexdigest(), "files": {k: hashlib.sha256(v).hexdigest() for k, v in sorted(flat.items())}},
              open(a.out + ".sha256.json", "w"), indent=1)
    print("%s: %d MiB, %d arquivos, releitura identica" % (a.out, a.size_mb, len(flat)))
    if not a.firmware:
        print("aviso: sem --firmware. Num Raspberry Pi esta imagem NAO inicia sozinha (falta o UEFI do pftf).")


if __name__ == "__main__":
    main()

