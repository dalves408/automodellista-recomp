"""Draws the borders that come with the game: tools/borders/pictures/*.png, and _template.png.

    python tools/borders/make_borders.py

Original flat, inked artwork in the spirit of the game's cartoon look; no logos, no photos, nothing from the disc.
Each is 2560x1440 and made to work wherever the strips fall: beside a 4:3 picture (320 pixels each side on a 16:9
screen, more on a wider one) and above and below a wide one. Needs Pillow and NumPy.
"""
import math
import random
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFont

W, H = 2560, 1440
S = 2                                   # drawn larger, then shrunk: smooth edges
OUT = Path(__file__).resolve().parent / 'pictures'
INK = (16, 18, 34)


def canvas(colour):
    im = Image.new('RGB', (W * S, H * S), colour)
    return im, ImageDraw.Draw(im)


def p(points):
    return [(x * S, y * S) for x, y in points]


def ramp(top, bottom, steps):
    """Flat bands of colour from top to bottom, like a cel painted sky."""
    im = Image.new('RGB', (W * S, H * S))
    d = ImageDraw.Draw(im)
    for i in range(steps):
        t = i / (steps - 1)
        c = tuple(round(a + (b - a) * t) for a, b in zip(top, bottom))
        d.rectangle([0, H * S * i // steps, W * S, H * S * (i + 1) // steps], fill=c)
    return im, d


def save(im, name, colours=128):
    im = im.resize((W, H), Image.LANCZOS)
    im = im.quantize(colours, method=Image.MEDIANCUT, dither=Image.NONE)
    im.save(OUT / name, optimize=True)
    print(name, (OUT / name).stat().st_size)


def mirror(im):
    """The left half again on the right, so both sides match."""
    half = im.crop((0, 0, W * S // 2, H * S))
    im.paste(half.transpose(Image.FLIP_LEFT_RIGHT), (W * S // 2, 0))
    return im


def halftone(d, colour, x0, x1, y0, y1, step, size):
    """Dots that grow along y from nothing to `size`."""
    row = 0
    y = y0
    while y < y1:
        r = size * (y - y0) / (y1 - y0)
        x = x0 + (step / 2 if row % 2 else 0)
        while x < x1:
            if r > 0.6:
                d.ellipse([(x - r) * S, (y - r) * S, (x + r) * S, (y + r) * S], fill=colour)
            x += step
        y += step * 0.866
        row += 1


def speed_lines():
    im, d = canvas((20, 58, 140))
    rnd = random.Random(7)
    cx, cy = W / 2, H / 2
    a = 0.0
    shades = [(32, 84, 184), (52, 120, 220), (14, 40, 104), (244, 246, 250), (252, 204, 40)]
    while a < math.tau:
        w = rnd.uniform(0.006, 0.03)
        c = rnd.choices(shades, (5, 4, 5, 1.6, 0.8))[0]
        r = rnd.uniform(620, 900)
        far = 2200
        d.polygon(p([(cx + r * math.cos(a + w / 2), cy + r * math.sin(a + w / 2)),
                     (cx + far * math.cos(a), cy + far * math.sin(a)),
                     (cx + far * math.cos(a + w), cy + far * math.sin(a + w))]), fill=c)
        a += w + rnd.uniform(0.0, 0.018)
    save(im, 'speed-lines.png')


def checkered():
    im, d = canvas((206, 28, 36))
    halftone(d, (164, 16, 28), 0, W, -400, H, 26, 12)
    # a waving flag down each side
    n, size = 4, 62

    def wave(v):
        return 26 * math.sin(v / 210.0)

    def cells(at, length):
        for i in range(-1, n):
            for j in range(-1, int(length / size) + 2):
                u0, u1, v0, v1 = i * size, (i + 1) * size, j * size, (j + 1) * size
                q = []
                for u, v in ((u0, v0), (u1, v0), (u1, v0 + size / 2), (u1, v1), (u0, v1), (u0, v0 + size / 2)):
                    o = u + wave(v)
                    q.append((at(o), v))
                d.polygon(p(q), fill=(246, 246, 242) if (i + j) % 2 else INK)
        edge = []
        for v in range(-20, int(length) + 40, 10):
            o = (n * size) + wave(v)
            edge.append((at(o), v))
        d.line(p(edge), fill=INK, width=12 * S, joint='curve')
        d.line(p(edge), fill=(252, 204, 40), width=5 * S, joint='curve')

    cells(lambda o: o, H)
    cells(lambda o: W - o, H)
    save(im, 'checkered-flag.png', 64)


def night_city():
    im, d = ramp((18, 16, 58), (232, 92, 120), 14)
    rnd = random.Random(21)
    for _ in range(150):
        x, y, r = rnd.uniform(0, W), rnd.uniform(0, 620), rnd.choice((1.5, 2, 3))
        d.ellipse([(x - r) * S, (y - r) * S, (x + r) * S, (y + r) * S], fill=(250, 236, 220))
    d.ellipse([190 * S, 130 * S, 350 * S, 290 * S], fill=(255, 236, 190))
    d.ellipse([232 * S, 116 * S, 372 * S, 256 * S], fill=(26, 20, 66))
    for base, colour, lit, lo, hi, chance in ((560, (74, 44, 110), (120, 70, 140), 90, 150, 0.25),
                                              (720, (44, 28, 84), (246, 176, 90), 110, 190, 0.35),
                                              (900, (22, 18, 50), (255, 214, 110), 130, 210, 0.45)):
        x = -30
        while x < W / 2 + 60:
            w = rnd.uniform(lo, hi)
            top = base + rnd.uniform(-170, 120)
            d.rectangle([x * S, top * S, (x + w) * S, H * S], fill=colour)
            if rnd.random() < 0.4:
                d.rectangle([(x + w * 0.45) * S, (top - 70) * S, (x + w * 0.45 + 6) * S, top * S], fill=colour)
                d.ellipse([(x + w * 0.45 - 5) * S, (top - 82) * S, (x + w * 0.45 + 11) * S, (top - 66) * S],
                          fill=(255, 70, 80))
            y = top + 26
            while y < H:
                k = x + 16
                while k + 14 < x + w - 8:
                    if rnd.random() < chance:
                        d.rectangle([k * S, y * S, (k + 13) * S, (y + 18) * S], fill=lit)
                    k += 27
                y += 36
            x += w + rnd.uniform(-4, 14)
    # the elevated road with its lamps and light trails
    d.rectangle([0, 1180 * S, W * S, 1330 * S], fill=(48, 50, 84))
    d.rectangle([0, 1180 * S, W * S, 1194 * S], fill=(140, 144, 184))
    d.rectangle([0, 1330 * S, W * S, H * S], fill=(14, 12, 34))
    for y, c, t in ((1222, (255, 74, 74), 9), (1244, (255, 150, 90), 5), (1280, (255, 246, 214), 9), (1300, (255, 214, 120), 5)):
        d.rectangle([0, y * S, W * S, (y + t) * S], fill=c)
    for x in range(90, W // 2, 230):
        d.rectangle([x * S, 1020 * S, (x + 9) * S, 1180 * S], fill=(140, 144, 184))
        d.rectangle([x * S, 1020 * S, (x + 66) * S, 1029 * S], fill=(140, 144, 184))
        d.polygon(p([(x + 34, 1030), (x + 70, 1030), (x + 108, 1180), (x - 2, 1180)]), fill=(112, 92, 112))
        d.rectangle([(x + 34) * S, 1027 * S, (x + 70) * S, 1036 * S], fill=(255, 240, 190))
    save(mirror(im), 'night-city.png')


def mountain_pass():
    im, d = ramp((70, 168, 226), (250, 236, 200), 12)

    def ridge(base, rough, seed, colour, edge):
        r = random.Random(seed)
        phase = [(r.uniform(0.002, 0.012), r.uniform(0, 7), r.uniform(0.3, 1.0)) for _ in range(5)]
        pts = [(x, base + rough * sum(k * math.sin(f * x + o) for f, o, k in phase) / 2) for x in range(-10, W // 2 + 40, 8)]
        d.polygon(p(pts + [(W // 2 + 40, H), (-10, H)]), fill=colour)
        d.line(p(pts), fill=edge, width=5 * S, joint='curve')
        return pts

    for cx, cy, z in ((120, 210, 1.0), (430, 330, 0.7), (760, 170, 0.9), (1080, 290, 0.8)):
        for dx, dy, r in ((-70, 14, 38), (-25, -14, 52), (34, -4, 46), (80, 16, 32)):
            x, y, r = cx + dx * z, cy + dy * z, r * z
            d.ellipse([(x - r) * S, (y - r) * S, (x + r) * S, (y + r) * S], fill=(252, 252, 250))
        d.rectangle([(cx - 104 * z) * S, (cy + 22 * z) * S, (cx + 110 * z) * S, (cy + 50 * z) * S], fill=(252, 252, 250))
    ridge(560, 90, 3, (122, 160, 196), (88, 124, 168))
    ridge(740, 90, 5, (66, 128, 120), (30, 74, 82))
    ridge(900, 70, 9, (226, 120, 44), (120, 48, 30))
    rnd = random.Random(4)
    trees = sorted(((rnd.uniform(-20, W / 2 + 20), rnd.uniform(890, 1120)) for _ in range(150)), key=lambda t: t[1])    # autumn, back to front
    for x, y in trees:
        r = 26 + (y - 890) * 0.13
        c, s = rnd.choice((((232, 84, 36), (176, 44, 32)), ((248, 176, 48), (206, 116, 30)), ((206, 48, 40), (142, 26, 36)),
                           ((96, 148, 60), (52, 100, 54))))
        d.ellipse([(x - r - 3) * S, (y - r - 3) * S, (x + r + 3) * S, (y + r + 3) * S], fill=INK)
        d.ellipse([(x - r) * S, (y - r) * S, (x + r) * S, (y + r) * S], fill=s)
        d.ellipse([(x - r) * S, (y - r) * S, (x + r * 0.62) * S, (y + r * 0.62) * S], fill=c)
    # the road with its guard rail
    d.rectangle([0, 1150 * S, W * S, H * S], fill=(74, 78, 92))
    d.rectangle([0, 1292 * S, W * S, H * S], fill=(60, 62, 76))
    for x in range(-40, W // 2 + 80, 170):
        d.rectangle([x * S, 1286 * S, (x + 96) * S, 1298 * S], fill=(248, 244, 232))
    for x in range(20, W // 2 + 40, 130):
        d.rectangle([x * S, 1110 * S, (x + 16) * S, 1196 * S], fill=INK)
    d.rectangle([0, 1104 * S, W * S, 1160 * S], fill=INK)
    d.rectangle([0, 1109 * S, W * S, 1155 * S], fill=(224, 228, 232))
    d.rectangle([0, 1126 * S, W * S, 1138 * S], fill=(150, 158, 170))
    save(mirror(im), 'mountain-pass.png')


def racing_stripes():
    im, d = canvas((236, 236, 230))
    k = 900                                     # the slant, over the picture's height
    x = -k - 200
    for w, c in ((520, (236, 236, 230)), (26, INK), (150, (24, 92, 190)), (26, INK), (70, (236, 236, 230)), (26, INK),
                 (150, (222, 40, 44)), (26, INK), (70, (236, 236, 230)), (26, INK), (60, (250, 200, 36)), (26, INK),
                 (260, (236, 236, 230))) * 4:
        d.polygon(p([(x + k, 0), (x + k + w, 0), (x + w, H), (x, H)]), fill=c)
        x += w
    save(mirror(im), 'racing-stripes.png', 48)


def carbon():
    y, x = np.mgrid[0:H * S, 0:W * S]
    cell = 14 * S
    u, v = x // cell, y // cell
    warp = (u + v) % 4 < 2                      # a 2x2 twill
    fx, fy = (x % cell) / cell, (y % cell) / cell
    bulge = np.where(warp, 1 - (2 * fx - 1) ** 2, 1 - (2 * fy - 1) ** 2)
    shine = 0.5 + 0.5 * np.sin((x + y) / (W * S) * 5.0)
    g = np.where(warp, 30, 46) + bulge * np.where(warp, 14, 22) + shine * 12
    px = np.stack([g, g + 1, g + 5], -1).clip(0, 255).astype(np.uint8)
    im = Image.fromarray(px, 'RGB')
    save(im, 'carbon.png', 64)


def template():
    """The strips each shape leaves, for drawing your own (README.txt). Its name starts with "_": not in the menu."""
    im = Image.new('RGB', (W, H), (34, 38, 54))
    d = ImageDraw.Draw(im)
    f = ImageFont.load_default(40)
    for shape, name, c in ((16 / 10, '16:10', (70, 92, 150)), (3 / 2, '3:2', (90, 120, 180)), (4 / 3, '4:3', (224, 228, 236))):
        w = H * shape
        d.rectangle([(W - w) / 2, 0, (W + w) / 2 - 1, H - 1], fill=c)
        d.text(((W - w) / 2 + 10, 20), name, font=f, fill=(20, 22, 34))
    for shape, name, c in ((18 / 9, '18:9', (200, 120, 40)), (20 / 9, '20:9', (210, 80, 50)), (21 / 9, '21:9', (180, 40, 60))):
        h = W / shape
        for y in ((H - h) / 2, (H + h) / 2):
            d.line([(0, y), (W, y)], fill=c, width=6)
        d.text((W / 2 - 50, (H - h) / 2 - 50), name, font=f, fill=c)
    d.text((W / 2, H / 2 - 40), "The game's picture covers the middle.", font=f, fill=(20, 22, 34), anchor='mm')
    d.text((W / 2, H / 2 + 30), 'What lies outside the shape you play in is seen.', font=f, fill=(20, 22, 34), anchor='mm')
    im.save(OUT / '_template.png', optimize=True)


if __name__ == '__main__':
    OUT.mkdir(exist_ok=True)
    for make in (speed_lines, checkered, night_city, mountain_pass, racing_stripes, carbon, template):
        make()
