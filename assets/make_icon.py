# Draws DockBar's program icon: a small desktop with a menu bar and three dock icons, the middle one magnified.
#   python make_icon.py        writes DockBar.ico and icon.png; needs numpy, scipy and Pillow
import os
import numpy as np
from PIL import Image, ImageChops, ImageDraw, ImageFilter
from make_wallpaper import THEMES, render

HERE = os.path.dirname(os.path.abspath(__file__))
# Per size: the bar's left, top, width and height, then the three icons' sizes, the gap between them and the line they
# stand on. Sizes up to 48 are drawn on whole pixels, which keeps them sharp where Windows shows them.
FIT = {
    16: ((3, 4, 10, 2), (2, 4, 2), 1, 12), 20: ((4, 5, 12, 2), (3, 4, 3), 1, 15), 24: ((4, 6, 16, 2), (4, 6, 4), 1, 18),
    32: ((6, 8, 20, 3), (5, 8, 5), 1, 24), 48: ((9, 12, 30, 4), (8, 12, 8), 1, 36),
}
BIG = ((192, 262, 640, 86), (169, 264, 169), 19, 766)   # on a 1024 grid
THEME = dict(THEMES['day'], sky=[(0, '#2a87ec'), (.34, '#5aaef6'), (.62, '#a3d7fb'), (.80, '#d4ecf6')], sun=((1.30, .62), .34, '#fff4cf', .40))
RIDGES = [(.70, [(.98, .95, .20)], .26), (.88, [(.10, 1.0, .24)], .34), (1.12, [(1.22, .95, .22)], .34)]

def squircle(size, box, scale=4):
    """The rounded square that src/icons.cpp gives every app: |x|^5 + |y|^5 = 1."""
    n = size * scale
    t = np.linspace(0, 2 * np.pi, 720, endpoint=False)
    c, s = np.cos(t), np.sin(t)
    x0, y0, w, h = [v * scale for v in box]
    pts = np.stack([x0 + w / 2 * (1 + np.sign(c) * abs(c) ** .4), y0 + h / 2 * (1 + np.sign(s) * abs(s) ** .4)], 1)
    m = Image.new('L', (n, n))
    ImageDraw.Draw(m).polygon([tuple(p) for p in pts], fill=255)
    return m.resize((size, size), Image.BOX)

def mark(size, bar, icons, gap, base):
    """White on black: the menu bar line and the three icons under it."""
    k = 8
    m = Image.new('L', (size * k, size * k))
    x, y, w, h = [v * k for v in bar]
    ImageDraw.Draw(m).rounded_rectangle([x, y, x + w - 1, y + h - 1], h / 2, fill=255)
    m = m.resize((size, size), Image.BOX)
    left = bar[0]
    for s in icons:
        m = ImageChops.lighter(m, squircle(size, (left, base - s, s, s), 8 if size <= 64 else 4))
        left += s + gap
    return m

def draw(size):
    grid = 1024 if size > 48 else size
    if grid == 1024:
        shape, m = squircle(1024, (34, 34, 956, 956)), mark(1024, *BIG)
    else:
        shape, m = squircle(size, (0, 0, size, size), 16), mark(size, *FIT[size])
    ground = render(THEME, grid, grid, 2 if grid == 1024 else 8, RIDGES).convert('RGBA')
    soft = m.filter(ImageFilter.GaussianBlur(grid * .016))
    shade = ImageChops.offset(soft, 0, round(grid * .014)).point(lambda v: v * .42)
    ground.paste((3, 44, 40, 255), (0, 0), shade)
    fade = np.linspace(0, 1, grid)[:, None, None]           # the white cools slightly towards the bottom
    white = np.uint8(np.broadcast_to(np.array([255, 255, 255]) * (1 - fade) + np.array([226, 240, 240]) * fade, (grid, grid, 3)))
    ground.paste(Image.fromarray(white).convert('RGBA'), (0, 0), m)
    if grid == 1024:                                        # a lit upper edge
        inner = squircle(1024, (39, 41, 946, 946))
        edge = ImageChops.subtract(shape, inner).point(lambda v: v * .38)
        ground.paste((255, 255, 255, 255), (0, 0), edge)
    out = Image.new('RGBA', (grid, grid))
    out.paste(ground, (0, 0), shape)
    return out if size == grid else out.resize((size, size), Image.LANCZOS)

if __name__ == '__main__':
    sizes = [draw(s) for s in (256, 128, 64, 48, 32, 24, 20, 16)]
    sizes[0].save(os.path.join(HERE, 'DockBar.ico'), sizes=[i.size for i in sizes], append_images=sizes[1:])
    draw(1024).resize((512, 512), Image.LANCZOS).save(os.path.join(HERE, 'icon.png'), optimize=True)
