#!/usr/bin/env python3
"""Draws the home-screen icons into platforms/web/assets/: the title's mark
(the sun's ring and the moon a moment before totality, the geometry of the
favicon in platforms/web/shell.html) in sumi on the backdrop grey, opaque and
full-bleed (iOS and Android round the corners themselves). The mark reaches
0.38 of the side from the ring's centre, inside the 0.40 safe zone of a
maskable icon, so one picture serves both purposes.

usage: python3 tools/make_icons.py    (needs Pillow)
"""
import os

from PIL import Image, ImageDraw

BACKDROP = (0xbd, 0xb9, 0xb5)
SUMI = (0x24, 0x21, 0x1d)
# The favicon's mark in its 30-unit box: the ring, centre (15, 15), radius 11,
# stroke 1.5; the moon, centre (18.6, 13.2), radius 10.4. It reaches 14.42
# units from the ring's centre (the moon's far edge).
RING, STROKE, MOON, MOON_R, REACH = 11.0, 1.5, (3.6, -1.8), 10.4, 14.42
SUPER = 8  # drawn this many times larger, then filtered down

OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'platforms', 'web', 'assets')


def icon(side):
    n = side * SUPER
    k = 0.38 * n / REACH  # pixels per unit
    image = Image.new('RGB', (n, n), BACKDROP)
    draw = ImageDraw.Draw(image)

    def disc(cx, cy, r, colour):
        draw.ellipse((cx - r, cy - r, cx + r, cy + r), fill=colour)

    c = n / 2
    disc(c, c, (RING + STROKE / 2) * k, SUMI)
    disc(c, c, (RING - STROKE / 2) * k, BACKDROP)
    disc(c + MOON[0] * k, c + MOON[1] * k, MOON_R * k, SUMI)
    return image.resize((side, side), Image.LANCZOS)


for name, side in [('apple-touch-icon.png', 180), ('icon-192.png', 192), ('icon-512.png', 512)]:
    icon(side).save(os.path.join(OUT, name), optimize=True)
