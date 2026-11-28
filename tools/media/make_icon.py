"""Auto Modellista Recomp's icon: a flat white helmet silhouette with a checkered visor and the AMR lettering, on the
game menus' purple (variant 3 below, the one chosen; the others were the alternatives). Every shape is drawn here.

    python tools/media/make_icon.py                 writes assets/icon.ico (16-256 px) and assets/icon-1024.png
    python tools/media/make_icon.py --sheet DIR     all ten variants, side by side, in DIR (v6-sheet.png)
"""
import argparse
import math
from pathlib import Path

from PIL import Image, ImageChops, ImageDraw, ImageFilter, ImageFont

S = 2048
FONTS = Path('C:/Windows/Fonts')
RED, NAVY, PURPLE, GOLD, ORANGE = (218, 40, 40), (16, 24, 84), (98, 66, 160), (246, 182, 30), (247, 148, 29)
BLACK, WHITE, CHARCOAL, BLUE, TEAL = (0, 0, 0), (255, 255, 255), (28, 28, 36), (36, 88, 166), (18, 140, 140)


def font(px):
    return ImageFont.truetype(str(FONTS / 'seguibl.ttf'), px)


def mask():
    return Image.new('L', (S, S), 0)


def shape(kind, *a, **k):
    m = mask()
    getattr(ImageDraw.Draw(m), kind)(*a, fill=255, **k)
    return m


def grow(m, r):
    return m.filter(ImageFilter.GaussianBlur(r * 0.6)).point(lambda v: 255 if v > 8 else 0)


def fill(img, m, color):
    img.paste(Image.new('RGBA', (S, S), color + (255,)), (0, 0), m)


def helmet_shapes(cx, cy, s, facing):
    def P(x, y):
        return (cx + facing * (x - 0.5) * s, cy + (y - 0.5) * s)

    pts = [P(0.5 + 0.45 * math.cos(math.radians(180 + k)), 0.48 + 0.42 * math.sin(math.radians(180 + k)))
           for k in range(0, 181, 4)]
    pts += [P(0.97, 0.55), P(0.96, 0.72), P(0.86, 0.84), P(0.18, 0.84), P(0.06, 0.70)]
    shell = shape('polygon', pts)
    visor = shape('polygon', [P(0.48, 0.40), P(0.98, 0.40), P(0.99, 0.60), P(0.52, 0.62)])
    trim = shape('rectangle', (min(P(0.06, 0.86)[0], P(0.88, 0.86)[0]), P(0, 0.86)[1],
                               max(P(0.06, 0.86)[0], P(0.88, 0.86)[0]), P(0, 0.90)[1]))
    crown = shape('line', [P(0.02, 0.66), P(0.26, 0.20), P(0.56, 0.06), P(0.80, 0.12)], width=int(s * 0.13),
                  joint='curve')
    return shell, visor, trim, crown, P


def checker_into(img, m, sq, a=BLACK, b=WHITE):
    lay = Image.new('RGBA', (S, S), (0, 0, 0, 0))
    d = ImageDraw.Draw(lay)
    for j, y in enumerate(range(0, S, sq)):
        for i, x in enumerate(range(0, S, sq)):
            d.rectangle((x, y, x + sq, y + sq), fill=a if (i + j) % 2 else b)
    img.paste(lay, (0, 0), m)


def icon(bg, helmet=WHITE, visor='checker', visor_col=NAVY, crown=None, label='AMR', label_col=WHITE,
         facing=1, speed=False, band=None, outline=None, underline=None, ring=None):
    img = Image.new('RGBA', (S, S), (0, 0, 0, 0))
    r = int(S * 0.2)
    plate = shape('rounded_rectangle', (60, 60, S - 60, S - 60), r)
    fill(img, plate, bg)
    lay = Image.new('RGBA', (S, S), (0, 0, 0, 0))
    if band:                                          # a lower band in another colour, the label on it
        fill(lay, shape('rectangle', (0, 1450, S, S)), band)
    if ring:
        ImageDraw.Draw(lay).rounded_rectangle((150, 150, S - 150, S - 150), r - 90, outline=ring, width=34)
    cx, cy, s = 1024, 900, 1400
    shell, vis, trim, crown_m, P = helmet_shapes(cx, cy, s, facing)
    if speed:
        d = ImageDraw.Draw(lay)
        for k, (y, w) in enumerate(((620, 420), (800, 560), (980, 360))):
            x1 = P(0.04, 0)[0] - facing * 60
            d.rounded_rectangle((min(x1, x1 - facing * w), y, max(x1, x1 - facing * w), y + 56), 28, fill=helmet)
    if outline:
        fill(lay, grow(shell, 30), outline)
        fill(lay, grow(trim, 30), outline)
    fill(lay, shell, helmet)
    if crown == 'checker':
        checker_into(lay, ImageChops.multiply(crown_m, shell), 64)
    elif crown:
        fill(lay, ImageChops.multiply(crown_m, shell), crown)
    if visor == 'checker':
        checker_into(lay, vis, 56)
    else:
        fill(lay, vis, visor_col)
        hl = shape('line', [P(0.58, 0.45), P(0.92, 0.45)], width=40)
        fill(lay, ImageChops.multiply(hl, vis), (130, 170, 255))
    fill(lay, trim, helmet)
    d = ImageDraw.Draw(lay)
    d.text((1024, 1660), label, font=font(330 if len(label) == 3 else 380), fill=label_col, anchor='mm')
    if underline:
        d.rounded_rectangle((680, 1830, 1368, 1870), 20, fill=underline)
    img.paste(lay, (0, 0), ImageChops.multiply(lay.split()[3], plate))
    return img


VARIANTS = [
    ('Red (the original)', dict(bg=RED)),
    ('Navy and gold', dict(bg=NAVY, label_col=GOLD, ring=GOLD)),
    ('Menu purple', dict(bg=PURPLE, underline=GOLD)),
    ('Black and gold', dict(bg=CHARCOAL, helmet=GOLD, label_col=GOLD)),
    ('White, red helmet', dict(bg=WHITE, helmet=RED, label_col=RED, outline=BLACK)),
    ('HUD orange', dict(bg=ORANGE, helmet=NAVY, label_col=NAVY)),
    ('Checker crown', dict(bg=RED, visor='solid', crown='checker')),
    ('Speed lines', dict(bg=BLUE, speed=True, label='AM')),
    ('Red over navy', dict(bg=RED, band=NAVY, label_col=WHITE)),
    ('Gold, facing left', dict(bg=GOLD, helmet=CHARCOAL, label_col=CHARCOAL, facing=-1)),
]


CHOSEN = 3
ASSETS = Path(__file__).resolve().parents[2] / 'assets'


def render(variant=CHOSEN, size=1024):
    return icon(**VARIANTS[variant - 1][1]).resize((size, size), Image.LANCZOS)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--sheet', default='')
    ap.add_argument('--only', type=int, default=0)
    a = ap.parse_args()
    if not a.sheet:
        big = render()
        big.save(ASSETS / 'icon-1024.png')
        big.save(ASSETS / 'icon.ico', sizes=[(16, 16), (24, 24), (32, 32), (48, 48), (64, 64), (128, 128), (256, 256)])
        print(ASSETS / 'icon.ico')
        return
    out = Path(a.sheet)
    out.mkdir(parents=True, exist_ok=True)
    tiles = []
    for i, (name, kw) in enumerate(VARIANTS, 1):
        if a.only and i != a.only:
            continue
        img = icon(**kw).resize((1024, 1024), Image.LANCZOS)
        img.save(out / f'v6-{i:02d}.png')
        tiles.append((i, name, img))
    cell, pad, cols = 300, 30, 5
    rows = (len(tiles) + cols - 1) // cols
    sheet = Image.new('RGB', (cols * (cell + pad) + pad, rows * (cell + 150) + pad), (36, 30, 60))
    d = ImageDraw.Draw(sheet)
    f = ImageFont.truetype(str(FONTS / 'segoeuib.ttf'), 26)
    for k, (i, name, img) in enumerate(tiles):
        x, y = pad + (k % cols) * (cell + pad), pad + (k // cols) * (cell + 150)
        big = img.resize((cell, cell), Image.LANCZOS)
        sheet.paste(big, (x, y), big)
        for sz, dx, dy in ((48, 0, 54), (24, 60, 66)):
            sm = img.resize((sz, sz), Image.LANCZOS)
            sheet.paste(sm, (x + dx, y + cell + dy), sm)
        d.text((x, y + cell + 12), f'{i}. {name}', font=f, fill=(255, 255, 255))
    sheet.save(out / 'v6-sheet.png')
    print(out / 'v6-sheet.png')


if __name__ == '__main__':
    main()
