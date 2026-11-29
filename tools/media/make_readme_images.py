"""The README's images (docs/images): the store pack's logo on its backdrop as a banner, and screenshots of the recomp.

    python tools/media/make_readme_images.py [store dir] [shots dir]

store dir: make_store_assets.py's output (out/store-<version>, its box/ and logo/); shots dir: captures of the game
at 16:9 (work/ws/readme_shots, from the drive scripts). Writes 1280-wide JPEGs so the repository stays small.
"""
import sys
from pathlib import Path

from PIL import Image, ImageFilter

ROOT = Path(__file__).resolve().parents[2]
OUT = ROOT / 'docs' / 'images'


def save(img, name, width=1280, quality=86):
    img = img.convert('RGB')
    if img.width > width:
        img = img.resize((width, round(img.height * width / img.width)), Image.LANCZOS)
    img.save(OUT / name, quality=quality, optimize=True, progressive=True)
    print(name, img.size, (OUT / name).stat().st_size // 1024, 'KB')


def banner(store):
    bg = Image.open(store / 'box' / 'backdrop-3840x2160.png').convert('RGB')
    w, h = bg.size
    band = bg.crop((0, int(h * 0.12), w, int(h * 0.12) + w * 9 // 32))       # 32:9
    soft = band.filter(ImageFilter.GaussianBlur(6))
    shade = Image.new('RGB', band.size, (24, 20, 70))
    band = Image.blend(soft, shade, 0.25)
    logo = Image.open(store / 'logo' / 'logo.png').convert('RGBA')
    lh = int(band.height * 0.74)
    logo = logo.resize((round(logo.width * lh / logo.height), lh), Image.LANCZOS)
    band.paste(logo, ((band.width - logo.width) // 2, (band.height - logo.height) // 2), logo)
    save(band, 'banner.jpg', width=1600)


def main():
    store = Path(sys.argv[1]) if len(sys.argv) > 1 else ROOT / 'out' / 'store-1.0.0'
    shots = Path(sys.argv[2]) if len(sys.argv) > 2 else ROOT / 'work' / 'ws' / 'readme_shots'
    OUT.mkdir(parents=True, exist_ok=True)
    banner(store)
    pick = {
        'race-speed.jpg': 'r_drive2.png', 'race-straight.jpg': 'r_drive1.png', 'race-start.jpg': 'r_fly1.png',
        'menu-main.jpg': 'm_main.png', 'menu-network.jpg': 'm_level.png', 'quick-match.jpg': 'm_search1.png',
        'menu-japanese.jpg': 'ja/m_network.png', 'f1-video.jpg': 'f1_video.png', 'f1-controls.jpg': 'f1_controls.png',
    }
    for out, src in pick.items():
        save(Image.open(shots / src), out)


if __name__ == '__main__':
    main()
