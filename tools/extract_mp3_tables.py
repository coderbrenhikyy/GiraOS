#!/usr/bin/env python3
"""Gera kernel/audio/mp3_tables.hpp com as tabelas normativas da ISO/IEC 11172-3
(Huffman do Anexo B e janela de sintese D[i] em forma inteira 'intwinbase').

As tabelas sao dados da norma; aqui sao lidas de bibliotecas compiladas ja
presentes no sistema (libmp3lame: struct ht[] resolvida pelas realocacoes ELF;
libmpg123: intwinbase[257]) apenas para evitar erros de digitacao. O decodificador
do GiraOS nao depende dessas bibliotecas: o header gerado e versionado no projeto.
"""

def _gira_read(*a, **kw):
    with open(*a, **kw) as _rf:
        return _rf.read()

import re, struct, subprocess, sys
LAME = "/usr/lib/x86_64-linux-gnu/libmp3lame.so.0"
MPG = "/usr/lib/x86_64-linux-gnu/libmpg123.so.0"
out_path = sys.argv[1] if len(sys.argv) > 1 else "kernel/audio/mp3_tables.hpp"

def segs(lib):
    ph = subprocess.run(["llvm-readobj", "-l", lib], capture_output=True, text=True).stdout
    s = []
    for blk in ph.split("ProgramHeader {")[1:]:
        if "PT_LOAD" not in blk: continue
        g = lambda k: int(re.search(k + r": (0x[0-9A-F]+|\d+)", blk).group(1), 0)
        s.append((g("VirtualAddress"), g("Offset"), g("FileSize")))
    return s

d = _gira_read(LAME, "rb")
S = segs(LAME)
v2o = lambda v: next(v - va + of for va, of, sz in S if va <= v < va + sz)
o2v = lambda o: next(o - of + va for va, of, sz in S if of <= o < of + sz)
rel = {int(a, 16): int(b, 16) for a, b in re.findall(r"0x([0-9A-F]+) R_X86_64_RELATIVE - 0x([0-9A-F]+)",
       subprocess.run(["llvm-readobj", "-r", LAME], capture_output=True, text=True).stdout)}
xl = [0,2,3,3,0,4,4,6,6,6,8,8,8,16,0,16,1,2,3,4,6,8,10,13,4,5,6,7,8,9,11,13,0,0]
lm = [0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,3,7,15,63,255,1023,8191,15,31,63,127,255,511,2047,8191,0,0]
ht = None
for off in range(0, len(d) - 34 * 24, 8):
    if all(struct.unpack_from("<II", d, off + i * 24) == (xl[i], lm[i]) for i in (1, 2, 3, 5, 13, 16, 17, 23, 24, 31)):
        ht = off; break
assert ht is not None, "ht[] nao encontrado"
hv = o2v(ht)
LINBITS = [0]*16 + [1,2,3,4,6,8,10,13,4,5,6,7,8,9,11,13] + [0, 0]
tables = []
for t in range(34):
    tp, lp = rel.get(hv + t * 24 + 8), rel.get(hv + t * 24 + 16)
    if t in (0, 4, 14) or tp is None:
        tables.append(None); continue
    xlen = 16 if t >= 16 and t < 32 else (xl[t] if t < 16 else 0)
    n = 16 if t >= 32 else xlen * xlen
    codes = struct.unpack_from("<%dH" % n, d, v2o(tp))
    lens = struct.unpack_from("<%dB" % n, d, v2o(lp))
    entries = []
    for i in range(n):
        if t >= 32:
            v, w, x, y = (i >> 3) & 1, (i >> 2) & 1, (i >> 1) & 1, i & 1
            signs = v + w + x + y
            val = i
        else:
            x, y = divmod(i, xlen)
            signs = (1 if x else 0) + (1 if y else 0)
            val = (x << 4) | y
        clen = lens[i] - signs
        code = codes[i] >> signs if t >= 32 else codes[i]   # count1: lame anexa os bits de sinal ao codigo
        entries.append((code, clen, val))
    tables.append((xlen, LINBITS[t], entries))

m = _gira_read(MPG, "rb")
pat = b"".join(struct.pack("<q", v) for v in [0,-1,-1,-1,-1,-1,-1,-2,-2,-2,-2,-3])
wo = m.find(pat)
assert wo >= 0
intwin = struct.unpack_from("<257q", m, wo)

with open(out_path, "w") as f:
    f.write("#pragma once\n// GERADO por tools/extract_mp3_tables.py — tabelas normativas ISO/IEC 11172-3.\n")
    f.write("// Huffman (Anexo B): {codigo, comprimento, valor}. valor = (x<<4)|y ou vwxy (count1).\n")
    f.write('#include "../../include/types.hpp"\nnamespace mp3tab {\nstruct Code { uint16_t code; uint8_t len; uint8_t val; };\n')
    for t, tb in enumerate(tables):
        if tb is None: continue
        xlen, lin, ents = tb
        f.write("constexpr Code T%d[] = {" % t + ",".join("{%d,%d,%d}" % e for e in ents) + "};\n")
    f.write("struct Table { const Code* codes; uint16_t count; uint8_t linbits; };\nconstexpr Table TABLES[34] = {\n")
    for t, tb in enumerate(tables):
        f.write("    {T%d, %d, %d},\n" % (t, len(tb[2]), tb[1]) if tb else "    {nullptr, 0, 0},\n")
    f.write("};\nconstexpr int32_t INTWINBASE[257] = {" + ",".join(str(v) for v in intwin) + "};\n}\n")
print("ok", out_path)

