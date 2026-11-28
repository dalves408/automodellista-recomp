"""Turn an upscaled texture into a pack file that follows the game's palette.

    py -3 tools/textures/make_indexed.py UPSCALED.png ORIGINAL.png [PACK_DIR]

ORIGINAL is the extracted texture (work/textures_extracted/<hash>_<W>x<H>_f0B.png,
an 8-bit indexed PNG with the game's palette); UPSCALED is your hi-res
version of it, any whole multiple of its size. Every pixel is snapped to the
nearest colour of the original palette (alpha included), and the result is
written as an 8-bit indexed PNG named

    <image hash>_<W>x<H>_i.png

in PACK_DIR (default: textures\\ next to the built game). The game draws it
with its palette of the moment, so a car sheet in any paint colour stays in
that colour at the higher resolution. Use it for textures the game recolours
(a car's body); everything else can go in the pack as an ordinary PNG/DDS
under its exact name.
"""
import csv
import os
import sys

import numpy as np
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))


def main():
    if len(sys.argv) < 3:
        print(__doc__)
        return 1
    up_path, orig_path = sys.argv[1], sys.argv[2]
    out_dir = sys.argv[3] if len(sys.argv) > 3 else os.path.join(ROOT, "build", "Release", "textures")
    orig = Image.open(orig_path)
    if orig.mode != "P":
        print("%s is not an indexed PNG: use the extracted texture (work/textures_extracted)." % orig_path)
        return 1
    name = os.path.basename(orig_path)
    image_hash = None
    idx = os.path.join(os.path.dirname(os.path.abspath(orig_path)), "index.csv")
    if os.path.exists(idx):
        for r in csv.DictReader(open(idx)):
            if r["file"] == name:
                image_hash = r.get("image_hash") or None
    if not image_hash:
        print("no image hash for %s in %s" % (name, idx))
        return 1
    w, h = orig.size
    up = Image.open(up_path).convert("RGBA")
    W, H = up.size
    if W % w or H % h or W // w != H // h:
        print("%s is %dx%d: it must be a whole multiple of %dx%d" % (up_path, W, H, w, h))
        return 1
    pal = np.array(orig.getpalette()[:768], np.int32).reshape(-1, 3)
    trns = orig.info.get("transparency", b"\xff" * 256)
    alpha = np.frombuffer(trns if isinstance(trns, bytes) else bytes([255] * 256), np.uint8).astype(np.int32)
    n = min(len(pal), 256)
    target = np.concatenate([pal[:n], alpha[:n, None]], 1)                 # (n, 4) RGBA
    used = np.unique(np.asarray(orig))                                    # snap only to colours the original uses
    target_used = target[used]
    px = np.asarray(up, np.int32).reshape(-1, 4)
    out = np.empty(len(px), np.uint8)
    for s in range(0, len(px), 1 << 16):
        chunk = px[s:s + (1 << 16)]
        d = ((chunk[:, None, :] - target_used[None, :, :]) ** 2 * np.array([2, 4, 1, 3])).sum(-1)
        out[s:s + len(chunk)] = used[d.argmin(1)]
    img = Image.fromarray(out.reshape(H, W), "P")
    img.putpalette(orig.getpalette())
    os.makedirs(out_dir, exist_ok=True)
    out_path = os.path.join(out_dir, "%s_%dx%d_i.png" % (image_hash, w, h))
    img.save(out_path, transparency=bytes(alpha.astype(np.uint8)))
    print("wrote %s (%dx%d, %dx the original)" % (out_path, W, H, W // w))
    return 0


if __name__ == "__main__":
    sys.exit(main())
