# Draws DockBar's wallpaper: hills whose ridges are made of the dock's own magnification curve, cos^2.
#   python make_wallpaper.py day|night WIDTH HEIGHT OUT.png        needs numpy, scipy and Pillow
import sys
import numpy as np
from PIL import Image
from scipy.interpolate import PchipInterpolator

def rgb(h): return np.array([int(h[i:i+2], 16) for i in (1, 3, 5)], float) / 255
def lin(c): return np.where(c <= .04045, c / 12.92, ((c + .055) / 1.055) ** 2.4)
def srgb(c): c = np.clip(c, 0, 1); return np.where(c <= .0031308, c * 12.92, 1.055 * c ** (1 / 2.4) - .055)
def ramp(t, stops):          # smooth through every stop, so no band shows where two colours meet
    return lin(np.clip(PchipInterpolator([s[0] for s in stops], [rgb(s[1]) for s in stops])(np.clip(t, 0, stops[-1][0])), 0, 1))
def shade(s, dark, mid, lit): # one curve from dark to lit that passes through mid
    a, m, b = rgb(dark), rgb(mid), rgb(lit); c = 2 * m - (a + b) / 2; s = s[..., None]
    return lin(np.clip((1 - s) ** 2 * a + 2 * s * (1 - s) * c + s ** 2 * b, 0, 1))
def swell(x, centre, half): # how much src/dock.cpp grows an icon at this distance from the pointer: cos(d * pi / 2), squared
    d = np.abs(x - centre) / half
    return np.where(d < 1, np.cos(np.minimum(d, 1) * np.pi / 2) ** 2, 0)

# Ridges, far to near: base height, bumps as (centre, half width, height), and how far down the light reaches.
# x runs 0..1.6 across a 16:10 screen; y is 0 at the top and 1 at the bottom.
RIDGES = [
    (.740, [(1.10, .95, .150), (-.10, .50, .050)], .16),
    (.800, [(.20, 1.05, .165), (1.75, .55, .070)], .20),
    (.880, [(1.34, .92, .190)], .24),
    (.985, [(.46, .98, .205), (1.90, .50, .060)], .26),
    (1.10, [(1.50, 1.05, .240), (-.30, .70, .150)], .28),
]
THEMES = {
    'day': dict(
        sky=[(0, '#3f9cf0'), (.26, '#74bdf8'), (.50, '#aedbfc'), (.66, '#dbf0fc'), (.78, '#f4f8ec')],
        sun=((1.34, .62), .42, '#fff4cf', .62),
        # shadow, body and lit colour of each hill
        hills=[('#94d0da', '#b5e2d6', '#e9f6d0'), ('#4db39a', '#84d08c', '#d8ee86'), ('#2b9459', '#58b84f', '#c3e05a'),
               ('#12704a', '#2d9a48', '#93cb49'), ('#07482f', '#13703f', '#4fa844')],
        rim=.42, contact=.34),
    'night': dict(
        sky=[(0, '#050f20'), (.28, '#0a2543'), (.50, '#12486c'), (.66, '#2b7896'), (.78, '#83bfbd')],
        sun=((1.34, .74), .25, '#8edad2', .40),
        hills=[('#1c5069', '#2f7787', '#93cfc0'), ('#0f3e54', '#1d626c', '#67ac9b'), ('#0a2d42', '#134d57', '#468b7c'),
               ('#062132', '#0c3843', '#2f6c64'), ('#03141f', '#07262f', '#1c4d4b')],
        rim=.30, contact=.42),
}

def paint(T, w, h, rows, ridges):
    """The given rows of a w x h picture, in linear light."""
    aspect = w / h
    x = (np.arange(w) + .5) / h - (aspect - 1.6) / 2      # the hills stay centred on any shape of screen
    X, Y = np.meshgrid(x, (rows + .5) / h)
    img = ramp(Y, T['sky'])
    (gx, gy), gr, gc, ga = T['sun']
    glow = np.exp(-(((X - gx) / 1.7) ** 2 + (Y - gy) ** 2) / gr ** 2)[..., None] * ga
    img = img * (1 - glow) + lin(rgb(gc)) * glow
    L = np.array([.62, .70, .36]); L /= np.linalg.norm(L)  # sun: right, up, and a little towards us
    land = np.zeros_like(X)
    for (base, bumps, reach), colours in zip(ridges, T['hills'][-len(ridges):]):
        line = base - sum(a * swell(x, c, r) for c, r, a in bumps)
        below = Y - line
        img = img * (1 - T['contact'] * land * np.exp(-np.clip(-below, 0, None) / .045))[..., None]  # hills shade hills, not the sky
        # The ground curves from facing up at the ridge to facing us lower down.
        d = np.clip(below / reach, 0, 1); turn = np.sqrt(1 - (1 - d) ** 2) * 1.28
        nx = np.gradient(line, x) * 2.1
        n = np.stack([np.broadcast_to(nx, X.shape), np.cos(turn), np.sin(turn)], -1)
        n /= np.linalg.norm(n, axis=-1, keepdims=True)
        ground = shade(np.clip((n @ L - .18) / .80, 0, 1), *colours)
        face = 1 / (1 + np.exp(-nx * 5))
        ground = ground + (1 - ground) * (np.exp(-(below / .0032) ** 2) * T['rim'] * (.25 + .75 * face) * .6)[..., None]
        cover = np.clip(below * h + .5, 0, 1)
        img = img * (1 - cover[..., None]) + ground * cover[..., None]
        land = np.maximum(land, cover)
    return img

def render(theme, W, H, ss=2, ridges=RIDGES):
    T = THEMES[theme] if isinstance(theme, str) else theme
    noise = np.random.default_rng(11)
    bands = []
    for top in range(0, H, 100):                           # in bands, to keep memory use small
        n = min(100, H - top)
        band = paint(T, W * ss, H * ss, np.arange(top * ss, (top + n) * ss), ridges)
        band = srgb(band.reshape(n, ss, W, ss, 3).mean((1, 3))) * 255
        band += (noise.random((n, W, 1)) - noise.random((n, W, 1))) * 1.5  # hides steps in the long gradients
        bands.append(np.clip(band + .5, 0, 255).astype('uint8'))
    return Image.fromarray(np.concatenate(bands))

if __name__ == '__main__':
    theme, W, H, out = sys.argv[1], int(sys.argv[2]), int(sys.argv[3]), sys.argv[4]
    render(theme, W, H).save(out)
