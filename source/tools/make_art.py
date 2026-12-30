#!/usr/bin/env python3
"""make_art.py COVER OUT_DIR ICONBOX POLY : menu art from the real cover (libretro-thumbnails, Named_Boxarts).
ICONBOX: x,y,size of the square of the cover for the icon. POLY: outline of the logo, x,y x,y ... in cover pixels."""
import sys
from PIL import Image, ImageDraw, ImageFilter
cover = Image.open(sys.argv[1]).convert("RGB"); out = sys.argv[2]
x, y, n = map(int, sys.argv[3].split(","))
cover.crop((x, y, x + n, y + n)).resize((48, 48), Image.LANCZOS).filter(ImageFilter.UnsharpMask(0.8, 80, 0)).save(f"{out}/icon.png")
polys = [[tuple(float(v) for v in p.split(",")) for p in a.split()] for a in sys.argv[4:]]
xs = [p[0] for q in polys for p in q]; ys = [p[1] for q in polys for p in q]; box = (int(min(xs)) - 2, int(min(ys)) - 2, int(max(xs)) + 3, int(max(ys)) + 3)
k = min(112 / (box[3] - box[1]), 236 / (box[2] - box[0])) * 4
size = (round((box[2] - box[0]) * k), round((box[3] - box[1]) * k))
face = cover.crop(box).resize(size, Image.LANCZOS).filter(ImageFilter.UnsharpMask(5, 90, 2)).convert("RGBA")
m = Image.new("L", size); d = ImageDraw.Draw(m)
for q in polys: d.polygon([((a - box[0]) * k, (b - box[1]) * k) for a, b in q], fill=255)
m = m.filter(ImageFilter.GaussianBlur(7)).point(lambda v: max(0, min(255, (v - 118) * 16)))      # round corners
face.putalpha(m)
c = Image.new("RGBA", (1024, 512)); px, py = (1024 - size[0]) // 2 - 6, (512 - size[1]) // 2 - 8
sh = Image.new("L", c.size); sh.paste(m.point(lambda v: v * 170 // 255), (px + 20, py + 22)); c.putalpha(sh.filter(ImageFilter.GaussianBlur(8)))
for i in range(14, 0, -1): c.paste(Image.new("RGBA", size, (24, 20, 34, 255)), (px + i, py + i), m)
c.alpha_composite(face, (px, py)); c.resize((256, 128), Image.LANCZOS).save(f"{out}/banner.png")
