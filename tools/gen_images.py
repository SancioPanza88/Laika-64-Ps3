#!/usr/bin/env python3
"""Genera platform/ps3/image_data.c: il logo di LAIKA 64 (tools/laika_logo.png) in ARGB 32 bit."""
import os, sys
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = sys.argv[1] if len(sys.argv) > 1 else os.path.join(HERE, 'laika_logo.png')
OUT = os.path.join(HERE, '..', 'platform', 'ps3', 'image_data.c')

def emit(name, im, out):
    w, h = im.size
    px = list(im.getdata())
    out.append('static const uint32_t %s_px[%d] = {' % (name, w * h))
    vals = ['0x%02X%02X%02X%02X' % (a, r, g, b) for (r, g, b, a) in px]
    for i in range(0, len(vals), 12):
        out.append(','.join(vals[i:i + 12]) + ',')
    out.append('};')
    out.append('const image_t g_%s = { %d, %d, %s_px };' % (name, w, h, name))

logo = Image.open(SRC).convert('RGBA')
logo = logo.crop(logo.getbbox())
out = ['/* File generato da tools/gen_images.py - non modificare a mano. */', '#include "gfx.h"', '']
for name, width in (('logo_small', 200), ('logo_big', 520)):
    im = logo.copy()
    im = im.resize((width, round(logo.size[1] * width / logo.size[0])), Image.LANCZOS)
    emit(name, im, out)
with open(OUT, 'w') as f:
    f.write('\n'.join(out) + '\n')
print('ok')
