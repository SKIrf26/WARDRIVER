#!/usr/bin/env python3
# Copyright (C) 2026 SKIrf Labs. GPL-3.0-or-later.
"""Put the portal screenshots from render_portal_shots.js (shots/*_raw.png, 780 x 1520) into a phone outline."""
import glob, os
from PIL import Image, ImageDraw
D = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'shots')
for raw in glob.glob(os.path.join(D, '*_raw.png')):
    s = Image.open(raw).convert('RGBA'); W, H = 828, 1568
    out = Image.new('RGBA', (W, H), (0, 0, 0, 0)); d = ImageDraw.Draw(out)
    d.rounded_rectangle((0, 0, W - 1, H - 1), radius=72, fill=(70, 73, 80, 255))
    d.rounded_rectangle((4, 4, W - 5, H - 5), radius=68, fill=(40, 42, 48, 255))
    m = Image.new('L', s.size, 0); ImageDraw.Draw(m).rounded_rectangle((0, 0, s.size[0] - 1, s.size[1] - 1), radius=48, fill=255)
    out.paste(s, (24, 24), m); out.save(raw.replace('_raw.png', '.png')); os.remove(raw)
