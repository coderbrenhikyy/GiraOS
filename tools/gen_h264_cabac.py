#!/usr/bin/env python3
"""Gera kernel/media/h264_cabac_tables.hpp: tabelas normativas do CABAC (ITU-T H.264, 9.3).

As tabelas (rangeTabLPS 9-44, transIdxLPS 9-45, valores m,n de inicializacao dos contextos
9-12 a 9-33 e os incrementos de contexto dos blocos 8x8 da tabela 9-43) sao copiadas do
libavcodec instalado no sistema, em vez de digitadas a mao, e conferidas aqui:
  - a maquina de estados inteira (transIdxMPS/transIdxLPS e a troca do MPS) e refeita a partir
    das regras da norma e comparada com a tabela do libavcodec;
  - valores conhecidos de cada tabela de inicializacao identificam qual e a do I e quais sao as
    de cabac_init_idc 0, 1 e 2 (no binario elas ficam na ordem PB0, PB1, PB2, I);
  - a tabela normAdjust8x8 (8-317) tambem precisa existir no binario.
So os contextos 0..459 sao gravados: o resto e do 4:4:4 (Cb/Cr como luma), fora do escopo.

Uso: python3 tools/gen_h264_cabac.py kernel/media/h264_cabac_tables.hpp
"""

def _gira_read(*a, **kw):
    with open(*a, **kw) as _rf:
        return _rf.read()

import glob
import sys

NCTX = 460


def main(out_path):
    libs = sorted(l for l in glob.glob('/usr/lib/*/libavcodec.so.*') if l.count('.') >= 3)
    if not libs:
        sys.exit('libavcodec nao encontrado')
    data = _gira_read(libs[-1], 'rb')

    def s8(b):
        return b - 256 if b > 127 else b

    base = data.find(bytes([128, 128, 128, 128, 128, 128, 123, 123, 116, 116, 111, 111, 105, 105])) - 512
    assert base > 0, 'rangeTabLPS nao encontrada'
    lps = data[base + 512: base + 1024]
    rtab = [[lps[q * 128 + 2 * s] for q in range(4)] for s in range(64)]
    for s in range(64):
        for q in range(4):
            assert lps[q * 128 + 2 * s] == lps[q * 128 + 2 * s + 1]
    trans_lps = [0, 0, 1, 2, 2, 4, 4, 5, 6, 7, 8, 9, 9, 11, 11, 12, 13, 13, 15, 15, 16, 16, 18, 18, 19, 19, 21, 21, 22, 22, 23, 24,
                 24, 25, 26, 26, 27, 27, 28, 29, 29, 30, 30, 30, 31, 32, 32, 33, 33, 33, 34, 34, 35, 35, 35, 36, 36, 36, 37, 37, 37, 38, 38, 63]
    mlps = data[base + 1024: base + 1280]
    for st in range(128):
        p, m = st >> 1, st & 1
        if p < 63:
            assert mlps[128 + st] == 2 * min(p + 1, 62) + m, ('transIdxMPS', st)
            assert mlps[127 - st] == 2 * trans_lps[p] + (1 - m if p == 0 else m), ('transIdxLPS', st)
    last8 = list(data[base + 1280: base + 1280 + 63])

    pat = bytes(v & 255 for v in [20, -15, 2, 54, 3, 74, 20, -15, 2, 54, 3, 74, -28, 127, -23, 104])
    offs = []
    j = data.find(pat)
    while j >= 0:
        offs.append(j)
        j = data.find(pat, j + 1)
    assert len(offs) == 4, offs
    tabs = [[(s8(data[o + 2 * i]), s8(data[o + 2 * i + 1])) for i in range(1024)] for o in offs]
    # identifica as tabelas por valores da norma (tabelas 9-13 e 9-18)
    known = {
        'I': {11: (0, 0), 73: (-17, 127), 85: (-17, 123), 399: (31, 21)},
        'PB0': {11: (23, 33), 73: (-27, 126), 85: (-7, 92)},
        'PB1': {11: (22, 25), 73: (-39, 127), 85: (0, 80)},
        'PB2': {11: (29, 16), 73: (-36, 127), 85: (11, 80)},
    }
    named = {}
    for nm, vals in known.items():
        hits = [t for t in tabs if all(t[k] == v for k, v in vals.items())]
        assert len(hits) == 1, (nm, [[t[k] for k in vals] for t in tabs])
        named[nm] = hits[0]

    sig8 = bytes([0, 1, 2, 3, 4, 5, 5, 4, 4, 3, 3, 4, 4, 4, 5, 5, 4, 4, 4, 4, 3, 3, 6, 7, 7, 7, 8, 9, 10, 9, 8, 7])
    k = data.find(sig8)
    assert k > 0, 'tabela 9-43 nao encontrada'
    sig8x8 = list(data[k:k + 63])
    v8 = bytes([20, 18, 32, 19, 25, 24, 22, 19, 35, 21, 28, 26, 26, 23, 42, 24, 33, 31, 28, 25, 45, 26, 35, 33, 32, 28, 51, 30, 40, 38, 36, 32, 58, 34, 46, 43])
    assert data.find(v8) > 0, 'normAdjust8x8 nao encontrada'

    out = []
    w = out.append
    w('#pragma once')
    w('// Tabelas normativas do CABAC (ITU-T H.264, secao 9.3): rangeTabLPS (tabela 9-44), transIdxLPS')
    w('// (9-45), valores (m, n) de inicializacao dos contextos 0..%d para fatias I e cabac_init_idc 0..2' % (NCTX - 1))
    w('// (tabelas 9-12 a 9-33) e incrementos de contexto dos blocos 8x8 (9-43, quadro).')
    w('// GERADO por tools/gen_h264_cabac.py (copiadas do libavcodec e conferidas contra a norma).')
    w('#include "../../include/types.hpp"')
    w('namespace h264::cabac_tab {')
    w('inline constexpr int NCTX = %d;' % NCTX)
    w('inline constexpr uint8_t RANGE_LPS[64][4] = {')
    for s in range(64):
        w('    {%s},' % ', '.join(str(v) for v in rtab[s]))
    w('};')
    w('inline constexpr uint8_t TRANS_LPS[64] = {%s};' % ', '.join(map(str, trans_lps)))
    for nm in ('I', 'PB0', 'PB1', 'PB2'):
        t = named[nm]
        w('inline constexpr int8_t INIT_%s[NCTX][2] = {' % nm)
        for i in range(0, NCTX, 10):
            w('    ' + ' '.join('{%d, %d},' % t[i + q] for q in range(min(10, NCTX - i))))
        w('};')
    w('inline constexpr uint8_t SIG_8x8[63] = {%s};' % ', '.join(map(str, sig8x8)))
    w('inline constexpr uint8_t LAST_8x8[63] = {%s};' % ', '.join(map(str, last8)))
    w('} // namespace h264::cabac_tab')
    with open(out_path, 'w') as _wf:
        _wf.write('\n'.join(out) + '\n')
    print('tabelas CABAC gravadas em', out_path)


if __name__ == '__main__':
    main(sys.argv[1] if len(sys.argv) > 1 else 'kernel/media/h264_cabac_tables.hpp')

