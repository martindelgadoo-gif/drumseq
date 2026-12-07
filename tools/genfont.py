#!/usr/bin/env python3
# Genera src/font8x8.h (ASCII 32..126) a partir de una TTF monoespaciada. Se corre una vez; el .h queda en el repo.
import sys
from PIL import Image, ImageDraw, ImageFont
ttf = sys.argv[1] if len(sys.argv) > 1 else "/usr/share/fonts/truetype/dejavu/DejaVuSansMono-Bold.ttf"
size = int(sys.argv[2]) if len(sys.argv) > 2 else 10
font = ImageFont.truetype(ttf, size)
rows = []
for code in range(32, 127):
    im = Image.new("L", (8, 8), 0)
    d = ImageDraw.Draw(im)
    d.text((0, 7), chr(code), font=font, fill=255, anchor='ls')
    px = im.load()
    glyph = []
    for y in range(8):
        b = 0
        for x in range(8):
            if px[x, y] > 100:
                b |= 0x80 >> x
        glyph.append(b)
    rows.append((code, glyph))
with open("src/font8x8.h", "w") as f:
    f.write("/* generado por tools/genfont.py: ASCII 32..126, 8x8, bit7 = pixel izquierdo */\n")
    f.write("static const unsigned char font8x8[95][8] = {\n")
    for code, g in rows:
        f.write("  {%s}, /* %s */\n" % (",".join("0x%02X" % b for b in g), repr(chr(code)).replace("*/", "* /")))
    f.write("};\n")
