"""Every texture in Auto Modellista's archives, as PNGs named the way the
game's runtime dump (AM_TEX_DUMP, src/am_texdump.c) names them, so the two
sets merge and a hi-res pack can match either.

    py -3 tools/textures/extract_textures.py [game_files] [out_dir]

Needs Pillow and numpy. Defaults: game_files next to this checkout's tools,
out_dir work/textures_extracted.

How the textures are stored (worked out from the Xbox build):
  * src/afs/*.afs are CRI AFS archives (afs.py). The texture packs are in
    afs01_xu/_xj/_xp (one per language); a few are elsewhere.
  * An entry is either plain or compressed with the game's LZ (amlz.py, the
    game's sub_000E59D0). Either way it holds a table of offsets and TIM2
    files (tim2.py), mostly 8-bit indexed with a 256-colour CLUT.
  * When the game loads one it uploads an NV2A P8 texture (format 0x0B):
    the indices Morton-swizzled, the CLUT un-swizzled from CSM1 into index
    order as B, G, R, A bytes. A 32-bit CLUT keeps its values; a 16-bit
    (A1B5G5R5) one is widened with c8 = (c5 - 1) * 255 // 31 (0 for 0 and
    1, 255 for 31) and the alpha bit as 0 or 255.
The name's hash is FNV-1a 64 over exactly those uploaded bytes, as
am_texdump_hash() computes it in the game. Checked against the runtime dump:
every dumped texture that comes from these archives has the same name here.

A picture the game could not upload as P8 (4-bit indices, non-power-of-two,
true colour) is saved too, named nohash_<archive>_<entry>_<n>_<W>x<H>.png:
there is no in-game hash to give it until one is seen in the runtime dump.
"""
import csv
import os
import sys
import time

import numpy as np
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from afs import read_afs, read_entry   # noqa: E402
from amlz import decompress            # noqa: E402
import tim2                            # noqa: E402

FNV_OFF, FNV_PRIME, MASK = 1469598103934665603, 1099511628211, 0xFFFFFFFFFFFFFFFF
CSM1 = np.array([tim2.csm1_index(i) for i in range(256)])


def fnv(data):
    h = FNV_OFF
    for x in data:
        h = ((h ^ x) * FNV_PRIME) & MASK
    return h


def _masks(w, h):
    x = y = 0
    bit = mb = 1
    while bit < w or bit < h:
        if bit < w:
            x |= mb; mb <<= 1
        if bit < h:
            y |= mb; mb <<= 1
        bit <<= 1
    return x, y


_SWZ = {}


def swizzle(ix, w, h):
    """Row-major bytes -> the NV2A's swizzled (Morton) order."""
    key = (w, h)
    if key not in _SWZ:
        mx, my = _masks(w, h)
        xs, ox = [], 0
        for _ in range(w):
            xs.append(ox); ox = (ox - mx) & mx
        ys, oy = [], 0
        for _ in range(h):
            ys.append(oy); oy = (oy - my) & my
        _SWZ[key] = (np.array(ys)[:, None] + np.array(xs)[None, :]).ravel()
    out = np.zeros(w * h, np.uint8)
    out[_SWZ[key]] = np.frombuffer(ix, np.uint8)
    return out.tobytes()


def widen5(c):
    return np.where(c == 31, 255, np.maximum(0, ((c - 1) * 255) // 31))


def game_palette(q):
    """The CLUT as the game uploads it: (n, 4) B, G, R, A in index order."""
    ct = q.clut_type & 0x3F
    order = CSM1 if q.colors == 256 and not (q.clut_type & 0x80) else np.arange(q.colors)
    if ct == 3:
        rgba = np.frombuffer(q.clut[:q.colors * 4], np.uint8).reshape(-1, 4)[order]
        return np.stack([rgba[:, 2], rgba[:, 1], rgba[:, 0], rgba[:, 3]], 1).astype(np.uint8)
    if ct == 1:
        v = np.frombuffer(q.clut[:q.colors * 2], "<u2").astype(int)[order]
        return np.stack([widen5((v >> 10) & 31), widen5((v >> 5) & 31), widen5(v & 31),
                         np.where(v & 0x8000, 255, 0)], 1).astype(np.uint8)
    if ct == 2:
        rgb = np.frombuffer(q.clut[:q.colors * 3], np.uint8).reshape(-1, 3)[order]
        return np.stack([rgb[:, 2], rgb[:, 1], rgb[:, 0], np.full(len(rgb), 255)], 1).astype(np.uint8)
    raise ValueError("CLUT type %d" % ct)


def pow2(v):
    return v and not (v & (v - 1))


def picture_image(q):
    """(PIL image, hash or None, image-only hash or None, note) for one TIM2
    picture. Indexed pictures come out as 8-bit indexed PNGs whose palette is
    the game's, in index order (with per-entry alpha), so make_indexed.py can
    put an upscaled version back on it."""
    w, h = q.width, q.height
    if q.img_type in (4, 5):
        pal = game_palette(q)                       # B G R A
        ix = np.frombuffer(tim2.indices(q), np.uint8).reshape(h, w)
        img = Image.fromarray(np.ascontiguousarray(np.minimum(ix, len(pal) - 1)), "P")
        rgb = np.zeros((256, 3), np.uint8); alpha = np.full(256, 255, np.uint8)
        rgb[:len(pal)] = pal[:, [2, 1, 0]]; alpha[:len(pal)] = pal[:, 3]
        img.putpalette(rgb.ravel().tolist())
        img.info["transparency"] = bytes(alpha)
        if q.img_type == 5 and q.colors == 256 and pow2(w) and pow2(h):
            texels = swizzle(tim2.indices(q), w, h)
            return img, fnv(texels + pal.tobytes()), fnv(texels), "P8"
        return img, None, None, "%d-bit indexed%s" % (8 if q.img_type == 5 else 4, "" if pow2(w) and pow2(h) else ", not 2^n")
    img = Image.fromarray(np.frombuffer(tim2.rgba(q), np.uint8).reshape(h, w, 4), "RGBA")
    return img, None, None, "true colour (type %d)" % q.img_type


def pictures(data):
    """Every TIM2 picture in data: (file offset, picture number, picture)."""
    i = 0
    while True:
        i = data.find(b"TIM2", i)
        if i < 0:
            return
        try:
            pics = tim2.parse(data, i)
        except ValueError:
            pics = []
        for n, q in enumerate(pics):
            yield i, n, q
        i += 4


def main():
    root = os.path.dirname(os.path.dirname(HERE))
    game = sys.argv[1] if len(sys.argv) > 1 else os.path.join(root, "game_files")
    out = sys.argv[2] if len(sys.argv) > 2 else os.path.join(root, "work", "textures_extracted")
    os.makedirs(out, exist_ok=True)
    afs_dir = os.path.join(game, "src", "afs")
    archives = sorted(f for f in os.listdir(afs_dir) if f.lower().endswith(".afs"))
    rows, seen = [], set()
    t0 = time.time()
    for arc in archives:
        path = os.path.join(afs_dir, arc)
        name = arc[:-4]
        count = 0
        for e in read_afs(path):
            if not e.size:
                continue
            raw = read_entry(path, e)
            sources = [("raw", raw)]
            try:
                d, used = decompress(raw)
                if abs(used - e.size) < 64 and b"TIM2" in d:
                    sources = [("lz", d)]
            except ValueError:
                pass
            for how, data in sources:
                for off, n, q in pictures(data):
                    try:
                        img, h, ih, note = picture_image(q)
                    except ValueError:
                        continue
                    key = h if h is not None else (name, e.index, off, n)
                    if key in seen:
                        continue
                    seen.add(key)
                    if h is not None:
                        fn = "%016x_%dx%d_f0B.png" % (h, q.width, q.height)
                    else:
                        fn = "nohash_%s_%03d_%06x_%d_%dx%d.png" % (name, e.index, off, n, q.width, q.height)
                    if img.mode == "P":
                        img.save(os.path.join(out, fn), transparency=img.info["transparency"])
                    else:
                        img.save(os.path.join(out, fn))
                    rows.append({"file": fn, "hash": "%016x" % h if h is not None else "",
                                 "image_hash": "%016x" % ih if ih is not None else "",
                                 "width": q.width, "height": q.height, "archive": arc, "entry": e.index,
                                 "storage": how, "tim2_offset": off, "picture": n,
                                 "clut_bits": {1: 16, 2: 24, 3: 32}.get(q.clut_type & 0x3F, 0),
                                 "mip_levels": q.mips, "kind": note})
                    count += 1
        print("%s: %d new textures (%d total, %.0f s)" % (arc, count, len(rows), time.time() - t0), flush=True)
    with open(os.path.join(out, "index.csv"), "w", newline="") as f:
        wr = csv.DictWriter(f, fieldnames=list(rows[0].keys()))
        wr.writeheader()
        wr.writerows(rows)
    print("done: %d textures in %s" % (len(rows), out))


if __name__ == "__main__":
    main()
