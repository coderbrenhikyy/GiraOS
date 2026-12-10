#!/usr/bin/env python3
# Gera arch/qca9565/ar9565_initvals.hpp a partir das tabelas do ath9k (Linux), licenca ISC.
# Uso: python3 -I tools/gen_ar9565_initvals.py > arch/qca9565/ar9565_initvals.hpp
# Fonte copiada sem alteracao em third_party/ath9k/ (ar9565_1p0_initvals.h, ar9565_1p1_initvals.h).
import os, re, sys
R = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'third_party', 'ath9k')
rd = lambda f: open(os.path.join(R, f), encoding='utf-8').read()
src0, src1 = rd('ar9565_1p0_initvals.h'), rd('ar9565_1p1_initvals.h')
# tabelas que o AR9565 reaproveita de outros chips (apelidos #define no proprio ath9k)
extra = rd('ar9330_1p1_initvals.h') + rd('ar9003_2p2_initvals.h')
lic = src0[:src0.index('*/') + 2]
tab = re.compile(r'static const u32 (\w+)\[\]\[(\d)\] = \{(.*?)\};', re.S)
ent = re.compile(r'\{([^{}]*)\}')
out = ['#pragma once', '// GERADO por tools/gen_ar9565_initvals.py a partir de third_party/ath9k/ (Linux ath9k). Nao editar a mao.',
       '// Tabelas de inicializacao do AR9565 (QCA9565) da Qualcomm Atheros, sob a licenca ISC abaixo.', lic,
       '#include "../../include/types.hpp"', '', 'namespace ar9565 {', '',
       'struct Ini { const uint32_t* v; uint32_t rows; uint8_t cols; };   // linha = reg, valor(es)', '']
names = {}
def emit(src, only=None):
    for m in tab.finditer(src):
        name, cols, body = m.group(1), int(m.group(2)), m.group(3)
        if only is not None and name not in only: continue
        rows = [r.strip() for r in ent.findall(body)]
        vals = []
        for r in rows:
            cells = [c.strip() for c in r.split(',') if c.strip()]
            assert len(cells) == cols, (name, r)
            vals.append(', '.join(c + ('u' if not c.endswith('u') else '') for c in cells))
        out.append('inline constexpr uint32_t %s_v[%d][%d] = {' % (name, len(rows), cols))
        out.extend('    {%s},' % v for v in vals)
        out.append('};')
        out.append('inline constexpr Ini %s = {&%s_v[0][0], %d, %d};' % (name, name, len(rows), cols))
        out.append('')
        names[name] = len(rows)
alias0 = re.findall(r'#define (ar9565_1p0_\w+) (\w+)', src0)
emit(extra, {b for _, b in alias0})
emit(src0)
for a, b in alias0:
    out.append('inline constexpr Ini %s = %s;' % (a, b)); names[a] = names[b]
for a, b in re.findall(r'#define (ar9565_1p1_\w+) (ar9565_1p0_\w+)', src1):
    out.append('inline constexpr Ini %s = %s;' % (a, b)); names[a] = names[b]
out.append('')
emit(src1)
out.append('} // namespace ar9565')
sys.stdout.write('\n'.join(out) + '\n')
sys.stderr.write('tabelas: %d, linhas: %d\n' % (len(names), sum(names.values())))
