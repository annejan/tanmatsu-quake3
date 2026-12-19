# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: CC0-1.0
#
# Usage: python3 tools/mkicon.py metadata
# Draws the app icon: a riveted steel tile with a glowing orange numeral III.
# Original art: not id Software's Quake III logo.
import sys
from PIL import Image, ImageDraw, ImageFilter

S = 512
out = sys.argv[1]
c = S / 2

img = Image.new("RGBA", (S, S), (0, 0, 0, 0))
d = ImageDraw.Draw(img)
d.rounded_rectangle((8, 8, S - 8, S - 8), radius=72, fill=(40, 30, 28, 255), outline=(16, 12, 12, 255), width=14)
d.rounded_rectangle((44, 44, S - 44, S - 44), radius=40, fill=(70, 56, 52, 255))
for x in (80, S - 80):
    for y in (80, S - 80):
        d.ellipse((x - 16, y - 16, x + 16, y + 16), fill=(26, 20, 20, 255))
        d.ellipse((x - 11, y - 13, x + 9, y + 7), fill=(150, 132, 124, 255))


def rune(draw, colour, w):
    for dx in (-100, 0, 100):
        draw.line([(c + dx, c - 130), (c + dx, c + 130)], fill=colour, width=w)
    for dy in (-140, 140):
        draw.line([(c - 150, c + dy), (c + 150, c + dy)], fill=colour, width=w)


glow = Image.new("RGBA", (S, S), (0, 0, 0, 0))
rune(ImageDraw.Draw(glow), (255, 90, 10, 200), 58)
img.alpha_composite(glow.filter(ImageFilter.GaussianBlur(18)))
rune(d, (255, 130, 30, 255), 34)
rune(d, (255, 230, 170, 255), 10)

for size in (16, 32, 64):
    img.resize((size, size), Image.LANCZOS).save(f"{out}/icon{size}.png")
