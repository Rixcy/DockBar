# Draws DockBar's own program icon: a small desktop with a menu bar and a dock.
from PIL import Image, ImageDraw
import os
n = 1024
m = Image.new("L", (n, n), 0)
pts = []
import math
for i in range(400):
    t = i * 2 * math.pi / 400
    c, s = math.cos(t), math.sin(t)
    pts.append((512 + 470 * math.copysign(abs(c) ** .4, c), 512 + 470 * math.copysign(abs(s) ** .4, s)))
ImageDraw.Draw(m).polygon(pts, fill=255)
bg = Image.new("RGBA", (n, n))
px = ImageDraw.Draw(bg)
for y in range(n):
    k = y / n
    px.line([(0, y), (n, y)], fill=(int(64 + 90 * k), int(140 - 50 * k), 255 - int(20 * k), 255))
px.rectangle([0, 0, n, 190], fill=(244, 246, 252, 255))
px.rounded_rectangle([150, 640, 874, 850], 70, fill=(244, 246, 252, 255))
for i, c in enumerate([(255, 95, 87), (255, 176, 46), (52, 199, 89), (0, 122, 255)]):
    px.rounded_rectangle([200 + i * 160, 680, 330 + i * 160, 810], 36, fill=c)
out = Image.new("RGBA", (n, n))
out.paste(bg, (0, 0), m)
here = os.path.dirname(os.path.abspath(__file__))
out.resize((256, 256), Image.LANCZOS).save(os.path.join(here, "DockBar.ico"), sizes=[(s, s) for s in (16, 20, 24, 32, 48, 64, 128, 256)])
