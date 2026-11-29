#!/usr/bin/env python3
"""Compila gli shader Cg di platform/ps3/shaders con cgcomp (PSL1GHT, serve libCg di NVIDIA)
e scrive un file C con tutti i programmi (e le varianti) come array, piu' una tabella per nome.

Uso: python3 tools/gen_shaders.py <cartella_shader> <file_c_uscita> [cartella_temporanea]
"""
import os
import subprocess
import sys

SRC = sys.argv[1]
OUT = sys.argv[2]
TMP = sys.argv[3] if len(sys.argv) > 3 else os.path.join(os.path.dirname(os.path.abspath(OUT)), 'shaders_tmp')
os.makedirs(TMP, exist_ok=True)

jobs = []  # (nome, file, tipo, definizioni)
jobs.append(('vs_main', 'vs_main.vcg', 'v', []))
for n in ('fp_copy', 'fp_mix', 'fp_fill', 'fp_fallback', 'fp_smooth'):
    jobs.append((n, n + '.fcg', 'f', []))
# passaggio di visualizzazione: SMOOTH x (niente, BLUR, SHARPEN) x SCREEN; i CRT (2, 3) senza filtri
for screen in (0, 1, 4, 5, 6, 7, 8):
    for smooth in (0, 1):
        for filt in (0, 1, 2):
            d = ['SMOOTH=%d' % smooth, 'BLUR=%d' % (1 if filt == 1 else 0), 'SHARPEN=%d' % (1 if filt == 2 else 0),
                 'SCREEN=%d' % screen]
            jobs.append(('fp_display_s%d_f%d_x%d' % (smooth, filt, screen), 'fp_display.fcg', 'f', d))
for screen in (2, 3):
    jobs.append(('fp_display_s0_f0_x%d' % screen, 'fp_display.fcg', 'f', ['SCREEN=%d' % screen]))
# combiner: filtro a 3 punti, profondita' dallo shader, dither dell'alfa
for p in (0, 1):
    for dz in (0, 1):
        for a in (0, 1):
            jobs.append(('fp_comb_p%d_d%d_a%d' % (p, dz, a), 'fp_comb.fcg', 'f', ['POINT3=%d' % p, 'ZOUT=%d' % dz, 'ADITHER=%d' % a]))

# il cgcomp del progetto (tools/cgcomp, con la correzione dei registri di uscita), altrimenti quello di PSL1GHT
cgcomp = os.environ.get('CGCOMP') or 'cgcomp'
here = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'cgcomp', 'cgcomp')
ps3dev = os.environ.get('PS3DEV')
if not os.environ.get('CGCOMP'):
    if os.path.exists(here):
        cgcomp = here
    elif ps3dev and os.path.exists(os.path.join(ps3dev, 'bin', 'cgcomp')):
        cgcomp = os.path.join(ps3dev, 'bin', 'cgcomp')

blobs = []
failed = 0
for name, src, kind, defs in jobs:
    out = os.path.join(TMP, name + ('.vpo' if kind == 'v' else '.fpo'))
    cmd = [cgcomp, '-' + kind] + ['-Wcg,-D' + d for d in defs] + [os.path.join(SRC, src), out]
    r = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, universal_newlines=True)
    if r.returncode != 0 or not os.path.exists(out) or os.path.getsize(out) < 32:
        failed += 1
        sys.stderr.write('ERRORE shader %s (%s %s):\n%s\n' % (name, src, ' '.join(defs), r.stdout))
        continue
    with open(out, 'rb') as f:
        data = f.read()
    blobs.append((name, data))
    print('%-28s %6d byte' % (name, len(data)))

if failed:
    sys.exit('%d shader non compilati' % failed)

lines = ['/* File generato da tools/gen_shaders.py durante la build: non modificare. */',
         '#include "shaders.h"', '']
for name, data in blobs:
    lines.append('static const unsigned char %s_data[%d] __attribute__((aligned(64))) = {' % (name, len(data)))
    for i in range(0, len(data), 24):
        lines.append(','.join('0x%02X' % b for b in data[i:i + 24]) + ',')
    lines.append('};')
lines.append('const shader_blob_t g_shader_blobs[] = {')
for name, data in blobs:
    lines.append('    { "%s", %s_data, %d },' % (name, name, len(data)))
lines.append('};')
lines.append('const int g_shader_blob_count = %d;' % len(blobs))
with open(OUT, 'w') as f:
    f.write('\n'.join(lines) + '\n')
print('%d shader in %s' % (len(blobs), OUT))
