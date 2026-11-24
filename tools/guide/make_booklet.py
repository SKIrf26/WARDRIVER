#!/usr/bin/env python3
# Copyright (C) 2026 SKIrf Labs. GPL-3.0-or-later.
"""Booklet imposition: make_booklet.py <guide.pdf> <output base name>  ->  _BOOKLET_flip-long-edge.pdf and _flip-short-edge.pdf"""
import sys
from pypdf import PdfReader, PdfWriter, PageObject, Transformation
src, base = sys.argv[1], sys.argv[2]
r = PdfReader(src); pages = list(r.pages); W, H = 612, 792
blank = None
n = len(pages)
while n % 4: pages.insert(len(pages) - 1, None); n += 1     # blanks go before the back cover
def sheet(l, rr, rot):
    s = PageObject.create_blank_page(width=H, height=W)    # landscape letter
    k = (W) / H                                             # scale a portrait page into half the sheet: 612/792
    for idx, p in ((0, l), (1, rr)):
        if p is None: continue
        t = Transformation().scale(k, k).translate(idx * H / 2 + (H / 2 - W * k) / 2, (W - H * k) / 2)
        s.merge_transformed_page(p, t)
    if rot: s.rotate(180); s.transfer_rotation_to_content()
    return s
for mode in ('long', 'short'):
    w = PdfWriter()
    for i in range(n // 4):
        w.add_page(sheet(pages[n - 1 - 2 * i], pages[2 * i], False))
        w.add_page(sheet(pages[2 * i + 1], pages[n - 2 - 2 * i], mode == 'short'))
    w.write(f'{base}_BOOKLET_flip-{mode}-edge.pdf')
print(n)
