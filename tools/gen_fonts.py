#!/usr/bin/env python3
"""Gera ui/font_faces.hpp: contornos TrueType (quadraticos), metricas, kerning
(GPOS 'kern', pares e classes) e digitos tabulares ('tnum') das familias
tipograficas embarcadas no GiraOS, num formato compacto proprio que o motor
de fontes do sistema (ui/ofont.hpp) le sem precisar de um parser de TrueType.

Familias (todas sob a SIL Open Font License 1.1 — ver docs/licencas/):
  Inter (interface), JetBrains Mono (codigo/terminal), Source Serif 4 (leitura).

Uso: gen_fonts.py <pasta_com_woff2_ou_ttf> [saida.hpp]
Requer: fonttools + brotli (pip install fonttools brotli).

Formato do fluxo de contornos (int16):
  por glifo:   ncontornos, depois por contorno: npontos, pontos...
  cada ponto:  (x*2 | no_contorno), y        (2 x int16)
"""
import os, sys
from fontTools.ttLib import TTFont

FACES = [
    # (identificador C++, arquivo, familia, peso)
    ("SANS_300", "inter-latin-300-normal.woff2", "Inter", 300),
    ("SANS_400", "inter-latin-400-normal.woff2", "Inter", 400),
    ("SANS_500", "inter-latin-500-normal.woff2", "Inter", 500),
    ("SANS_600", "inter-latin-600-normal.woff2", "Inter", 600),
    ("SANS_700", "inter-latin-700-normal.woff2", "Inter", 700),
    ("MONO_400", "jetbrains-mono-latin-400-normal.woff2", "JetBrains Mono", 400),
    ("MONO_700", "jetbrains-mono-latin-700-normal.woff2", "JetBrains Mono", 700),
    ("SERIF_400", "source-serif-4-latin-400-normal.woff2", "Source Serif 4", 400),
    ("SERIF_700", "source-serif-4-latin-700-normal.woff2", "Source Serif 4", 700),
]
TNUM_BASE = 0xE000  # digitos tabulares ficam em U+E000..U+E009 (uso privado)
KERN_MIN = 4        # pares com |ajuste| menor que isto (unidades) sao descartados


def lookups_for(table, tag):
    """Indices de lookup ligados a uma feature (qualquer script/idioma)."""
    out = []
    if not table or not table.table.FeatureList:
        return out
    for fr in table.table.FeatureList.FeatureRecord:
        if fr.FeatureTag == tag:
            for li in fr.Feature.LookupListIndex:
                if li not in out:
                    out.append(li)
    return out


def subtables(lookup):
    for st in lookup.SubTable:
        if lookup.LookupType in (7, 9) and hasattr(st, "ExtSubTable"):
            yield st.ExtSubTable
        else:
            yield st


def kerning(font, glyph_of_cp):
    """Ajustes de avanco (XAdvance do 1o glifo) para todos os pares do conjunto."""
    if "GPOS" not in font:
        return {}
    gpos = font["GPOS"]
    names = {g: cp for cp, g in glyph_of_cp.items()}
    pairs = {}
    lookup_list = gpos.table.LookupList.Lookup
    for li in lookups_for(gpos, "kern"):
        lk = lookup_list[li]
        # Dentro de um lookup, o 1o subtable que casa o par (g1, g2) encerra a busca:
        # formato 1 casa so os pares listados; formato 2 casa qualquer g2 quando g1 e coberto.
        done = set()
        for st in subtables(lk):
            if not hasattr(st, "Format") or type(st).__name__ != "PairPos":
                continue
            cov = st.Coverage.glyphs
            if st.Format == 1:
                for i, g1 in enumerate(cov):
                    if g1 not in names:
                        continue
                    for rec in st.PairSet[i].PairValueRecord:
                        g2 = rec.SecondGlyph
                        if g2 not in names or (g1, g2) in done:
                            continue
                        done.add((g1, g2))
                        v = getattr(rec.Value1, "XAdvance", 0) if rec.Value1 is not None else 0
                        if v:
                            k = (names[g1], names[g2])
                            pairs[k] = pairs.get(k, 0) + v
            elif st.Format == 2:
                cd1 = st.ClassDef1.classDefs if st.ClassDef1 else {}
                cd2 = st.ClassDef2.classDefs if st.ClassDef2 else {}
                for g1 in set(cov):
                    if g1 not in names:
                        continue
                    row = st.Class1Record[cd1.get(g1, 0)].Class2Record
                    for g2 in names:
                        if (g1, g2) in done:
                            continue
                        done.add((g1, g2))
                        val = row[cd2.get(g2, 0)].Value1
                        v = getattr(val, "XAdvance", 0) if val is not None else 0
                        if v:
                            k = (names[g1], names[g2])
                            pairs[k] = pairs.get(k, 0) + v
    return {k: v for k, v in pairs.items() if abs(v) >= KERN_MIN}


def tnum_map(font, glyph_of_cp):
    """Substituicao simples da feature 'tnum' para os digitos 0-9."""
    if "GSUB" not in font:
        return {}
    gsub = font["GSUB"]
    res = {}
    for li in lookups_for(gsub, "tnum"):
        lk = gsub.table.LookupList.Lookup[li]
        for st in subtables(lk):
            mapping = getattr(st, "mapping", None)
            if not mapping:
                continue
            for d in range(10):
                g = glyph_of_cp.get(0x30 + d)
                if g in mapping and d not in res:
                    res[d] = mapping[g]
    return res


def outline(glyf, gname):
    g = glyf[gname]
    if g.numberOfContours == 0:
        return [], (0, 0, 0, 0)
    coords, ends, flags = g.getCoordinates(glyf)
    contours, start = [], 0
    for e in ends:
        pts = []
        for i in range(start, e + 1):
            x, y = coords[i]
            pts.append((int(round(x)), int(round(y)), flags[i] & 1))
        start = e + 1
        if len(pts) >= 2:
            contours.append(pts)
    xs = [p[0] for c in contours for p in c] or [0]
    ys = [p[1] for c in contours for p in c] or [0]
    return contours, (min(xs), min(ys), max(xs), max(ys))


def build_face(path):
    font = TTFont(path)
    if "glyf" not in font:
        raise SystemExit(f"{path}: sem tabela glyf (CFF nao suportado pelo gerador)")
    cmap = font.getBestCmap()
    glyph_of_cp = {cp: g for cp, g in cmap.items() if cp <= 0xFFFF and cp >= 0x20}
    glyf, hmtx = font["glyf"], font["hmtx"]
    os2, hhea, head = font["OS/2"], font["hhea"], font["head"]
    tn = tnum_map(font, glyph_of_cp)
    entries = dict(glyph_of_cp)
    for d, g in tn.items():
        entries[TNUM_BASE + d] = g
    glyphs, stream = [], []
    for cp in sorted(entries):
        gname = entries[cp]
        contours, bbox = outline(glyf, gname)
        off = len(stream)
        stream.append(len(contours))
        for c in contours:
            stream.append(len(c))
            for x, y, on in c:
                stream.append(x * 2 + on)
                stream.append(y)
        adv = hmtx[gname][0]
        glyphs.append((cp, adv, bbox, off))
    assert max(abs(v) for v in stream) < 32768, "coordenada fora de int16"
    kern = kerning(font, glyph_of_cp)
    asc = os2.sTypoAscender if os2.sTypoAscender else hhea.ascent
    desc = -(os2.sTypoDescender if os2.sTypoDescender else hhea.descent)
    gap = os2.sTypoLineGap
    cap = getattr(os2, "sCapHeight", 0) or int(head.unitsPerEm * 0.7)
    xh = getattr(os2, "sxHeight", 0) or int(head.unitsPerEm * 0.5)
    return dict(upem=head.unitsPerEm, asc=asc, desc=desc, gap=gap, cap=cap, xh=xh,
                glyphs=glyphs, stream=stream, kern=sorted(kern.items()))


def c_array(vals, per=24):
    lines = []
    for i in range(0, len(vals), per):
        lines.append(",".join(str(v) for v in vals[i:i + per]))
    return ",\n".join(lines)


def main():
    src = sys.argv[1]
    out = sys.argv[2] if len(sys.argv) > 2 else os.path.join(os.path.dirname(__file__), "..", "ui", "font_faces.hpp")
    parts = ["#pragma once",
             "// GERADO por tools/gen_fonts.py — nao editar a mao.",
             "// Contornos, metricas e kerning de Inter, JetBrains Mono e Source Serif 4",
             "// (SIL Open Font License 1.1; textos das licencas em docs/licencas/).",
             "#include \"../include/types.hpp\"", "", "namespace gfont::faces {", "",
             "struct OGlyph { uint16_t cp; uint16_t adv; int16_t x0, y0, x1, y1; uint32_t off; };",
             "struct OKern { uint32_t pair; int16_t v; };",
             "struct OFace {",
             "    const char* family; uint16_t weight; uint16_t upem;",
             "    int16_t asc, desc, gap, cap, xh;",
             "    const OGlyph* glyphs; uint32_t nglyphs;",
             "    const int16_t* out; uint32_t nout;",
             "    const OKern* kern; uint32_t nkern;",
             "};", f"constexpr uint32_t TNUM_BASE = 0x{TNUM_BASE:X};", ""]
    table = []
    total = 0
    for ident, fname, fam, wt in FACES:
        p = os.path.join(src, fname)
        if not os.path.exists(p):
            p = os.path.splitext(p)[0] + ".ttf"
        f = build_face(p)
        g = f["glyphs"]
        parts.append(f"// {fam} {wt}: {len(g)} glifos, {len(f['kern'])} pares de kerning")
        parts.append(f"inline constexpr OGlyph {ident}_G[] = {{")
        parts.append(",\n".join(f"{{{cp},{adv},{b[0]},{b[1]},{b[2]},{b[3]},{off}}}" for cp, adv, b, off in g))
        parts.append("};")
        parts.append(f"inline constexpr int16_t {ident}_O[] = {{")
        parts.append(c_array(f["stream"]))
        parts.append("};")
        kern = f["kern"] or [((0, 0), 0)]
        parts.append(f"inline constexpr OKern {ident}_K[] = {{")
        parts.append(",\n".join(",".join(f"{{0x{(a << 16) | b:08X}u,{v}}}" for (a, b), v in kern[i:i + 8]) for i in range(0, len(kern), 8)))
        parts.append("};")
        nk = len(f["kern"])
        table.append(f"    {{\"{fam}\", {wt}, {f['upem']}, {f['asc']}, {f['desc']}, {f['gap']}, {f['cap']}, {f['xh']}, "
                     f"{ident}_G, {len(g)}, {ident}_O, {len(f['stream'])}, {ident}_K, {nk}}},")
        total += len(g) * 16 + len(f["stream"]) * 2 + nk * 8
        parts.append("")
    parts.append("enum FaceId : uint8_t { " + ", ".join(f"{ident} = {i}" for i, (ident, *_r) in enumerate(FACES)) + f", FACE_COUNT = {len(FACES)} }};")
    parts.append("inline constexpr OFace FACES[FACE_COUNT] = {")
    parts += table
    parts.append("};")
    parts.append("")
    parts.append("} // namespace gfont::faces")
    with open(out, "w") as fo:
        fo.write("\n".join(parts) + "\n")
    print(f"{out}: {len(FACES)} faces, ~{total // 1024} KiB de dados")


if __name__ == "__main__":
    main()

