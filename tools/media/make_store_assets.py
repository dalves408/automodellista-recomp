"""The release's image pack: icons, a transparent logo, box covers, a backdrop and screenshots, in the game menus'
style (after Halo 2 Recomp's make_store_assets.py). The logo and the icon are drawn here (tools/media/make_icon.py);
the backdrop, the cover's picture and the screenshots are captures of the recomp running.

    python tools/media/make_store_assets.py --version 1.0.0 --backdrop <capture> --cover <capture>
                                            --shots <capture> [<capture> ...]

Captures: AM_SHOT_DIR=<dir> AM_SHOT_EVERY=<flips> AM_SHOT_KEEP=1 keeps every Nth presented frame as a .bmp
(src/d3d11_backend.c). Writes out/store-<version>/ (git-ignored):
    icon/         icon-1024.png ... icon-32.png and icon.ico
    logo/         logo.png (the wordmark on transparency) and logo-icon.png (the icon beside it)
    box/          cover-1200x1800.png, cover-600x900.png (2:3) and backdrop-3840x2160.png (16:9, no text)
    screenshots/  NN.png at the capture's size and NN-1920x1080.png
"""
import argparse
import shutil
import sys
from pathlib import Path

from PIL import Image, ImageDraw, ImageEnhance, ImageFilter, ImageFont

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(Path(__file__).resolve().parent))
import make_icon                                          # noqa: E402

FONTS = Path('C:/Windows/Fonts')
PURPLE, PURPLE_DK, PURPLE_LT = (98, 66, 160), (58, 38, 112), (128, 98, 190)
NAVY, BLUE, GOLD, WHITE, BLACK, SHADOW = (12, 18, 70), (36, 88, 166), (246, 182, 30), (255, 255, 255), (0, 0, 0), (40, 34, 96)


def font(name, px):
    return ImageFont.truetype(str(FONTS / name), px)


def wordmark(scale=1.0):
    """AUTO MODELLISTA in the menus' heavy white lettering (black edge, navy drop shadow), over the title tag's
    gold-rimmed navy RECOMP. On transparency."""
    big = font('seguibl.ttf', int(250 * scale))
    probe = ImageDraw.Draw(Image.new('RGBA', (1, 1)))
    lines = ('AUTO', 'MODELLISTA')
    widths = [probe.textlength(t, font=big) for t in lines]
    pad = int(60 * scale)
    w = int(max(widths)) + 2 * pad
    h = int(780 * scale) + 2 * pad
    img = Image.new('RGBA', (w, h), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    stroke, off = int(14 * scale), int(16 * scale)
    for k, t in enumerate(lines):
        y = pad + int(k * 250 * scale)
        d.text((w / 2 + off, y + off * 1.2), t, font=big, fill=SHADOW, anchor='ma', stroke_width=stroke,
               stroke_fill=SHADOW)
        d.text((w / 2, y), t, font=big, fill=WHITE, anchor='ma', stroke_width=stroke, stroke_fill=BLACK)
    tw, th = int(860 * scale), int(200 * scale)
    x0, y0 = (w - tw) // 2, pad + int(560 * scale)
    r = th // 2
    d.rounded_rectangle((x0 - 8, y0 - 8, x0 + tw + 8, y0 + th + 8), r + 8, fill=BLACK)
    d.rounded_rectangle((x0, y0, x0 + tw, y0 + th), r, fill=GOLD)
    m = int(22 * scale)
    d.rounded_rectangle((x0 + m, y0 + m, x0 + tw - m, y0 + th - m), r - m, fill=BLUE)
    small = font('seguibl.ttf', int(130 * scale))
    d.text((w / 2 + 6 * scale, y0 + th / 2 + 6 * scale), 'R E C O M P', font=small, fill=SHADOW, anchor='mm')
    d.text((w / 2, y0 + th / 2), 'R E C O M P', font=small, fill=WHITE, anchor='mm')
    return img.crop(img.getbbox())


def capture(path):
    """A capture with any black letterbox bars cut off (the window's bars round a narrower picture)."""
    img = Image.open(path).convert('RGB')
    grey = img.convert('L')
    w, h = grey.size

    def dark_row(y):
        return grey.crop((0, y, w, y + 1)).getextrema()[1] < 12

    def dark_col(x):
        return grey.crop((x, 0, x + 1, h)).getextrema()[1] < 12

    t, b, l, r = 0, h, 0, w
    while t < h // 4 and dark_row(t): t += 1
    while b > h * 3 // 4 and dark_row(b - 1): b -= 1
    while l < w // 4 and dark_col(l): l += 1
    while r > w * 3 // 4 and dark_col(r - 1): r -= 1
    return img.crop((l, t, r, b))


def fit(img, w, h):
    """Scaled to cover w x h, centred, cropped."""
    s = max(w / img.width, h / img.height)
    big = img.resize((max(w, round(img.width * s)), max(h, round(img.height * s))), Image.LANCZOS)
    x, y = (big.width - w) // 2, (big.height - h) // 2
    return big.crop((x, y, x + w, y + h))


def checker(d, x0, y0, x1, sq):
    for i, x in enumerate(range(x0, x1, sq)):
        d.rectangle((x, y0, x + sq, y0 + sq), fill=BLACK if i % 2 else WHITE)
        d.rectangle((x, y0 + sq, x + sq, y0 + 2 * sq), fill=WHITE if i % 2 else BLACK)


def cover(bg, w=1200, h=1800, focus=0.5):
    """2:3 box art: the capture filling the box, the purple frame across the top with the wordmark, the checkered
    strip and the icon at the bottom."""
    s = h / bg.height
    big = bg.resize((round(bg.width * s), h), Image.LANCZOS)
    x = int((big.width - w) * focus)
    art = big.crop((x, 0, x + w, h))
    art = ImageEnhance.Color(art).enhance(1.15)
    img = art.convert('RGBA')
    d = ImageDraw.Draw(img)
    band_h = 640
    band = Image.new('RGBA', (w, band_h), PURPLE + (255,))
    bd = ImageDraw.Draw(band)
    for xx in range(0, 300, 44):
        bd.rectangle((xx, 0, xx + 20, band_h), fill=PURPLE_LT)
    fade = Image.linear_gradient('L').resize((w, band_h)).point(lambda v: 255 if v < 200 else int(255 * (255 - v) / 55))
    img.paste(band, (0, 0), fade)
    logo = wordmark(0.9)
    logo = logo.resize((int(w * 0.86), int(logo.height * w * 0.86 / logo.width)), Image.LANCZOS)
    img.alpha_composite(logo, ((w - logo.width) // 2, 60))
    checker(d, 0, h - 120, w, 60)
    ic = make_icon.render(size=200)
    img.alpha_composite(ic, (40, h - 340))
    return img.convert('RGB')


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--version', required=True)
    ap.add_argument('--backdrop', required=True)
    ap.add_argument('--cover', required=True)
    ap.add_argument('--cover-focus', type=float, default=0.5, help='0 left .. 1 right: where the cover is cut')
    ap.add_argument('--shots', nargs='+', required=True)
    a = ap.parse_args()
    out = ROOT / 'out' / f'store-{a.version}'
    if out.exists():
        shutil.rmtree(out)
    for sub in ('icon', 'logo', 'box', 'screenshots'):
        (out / sub).mkdir(parents=True)

    big = make_icon.render(size=1024)
    for size in (1024, 512, 256, 128, 64, 32):
        big.resize((size, size), Image.LANCZOS).save(out / 'icon' / f'icon-{size}.png')
    shutil.copyfile(ROOT / 'assets' / 'icon.ico', out / 'icon' / 'icon.ico')

    logo = wordmark(1.0)
    logo.save(out / 'logo' / 'logo.png')
    ic = big.resize((logo.height, logo.height), Image.LANCZOS)
    both = Image.new('RGBA', (ic.width + 60 + logo.width, logo.height), (0, 0, 0, 0))
    both.alpha_composite(ic, (0, 0))
    both.alpha_composite(logo, (ic.width + 60, 0))
    both.save(out / 'logo' / 'logo-icon.png')

    c = cover(capture(a.cover), focus=a.cover_focus)
    c.save(out / 'box' / 'cover-1200x1800.png')
    c.resize((600, 900), Image.LANCZOS).save(out / 'box' / 'cover-600x900.png')
    fit(capture(a.backdrop), 3840, 2160).save(out / 'box' / 'backdrop-3840x2160.png')

    for i, shot in enumerate(a.shots, 1):
        img = capture(shot)
        img.save(out / 'screenshots' / f'{i:02d}.png')
        fit(img, 1920, 1080).save(out / 'screenshots' / f'{i:02d}-1920x1080.png')
    print(out)


if __name__ == '__main__':
    main()
