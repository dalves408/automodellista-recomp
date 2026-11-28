"""Palette-following pack files (<image_hash>_<W>x<H>_i.png) for every
upscaled texture whose original is an 8-bit indexed PNG: each upscaled
pixel snapped to the nearest colour (alpha included) the original uses, on
the GPU. The game draws these with whatever palette it has loaded, so a car
sheet stays in the paint colour picked (see make_indexed.py for one file).

    python batch_indexed.py --orig textures_all --up out_png --dst out_i
"""
import argparse, csv, os, pathlib, time
import numpy as np
import torch
from PIL import Image

WGT = torch.tensor([2.0, 4.0, 1.0, 3.0])


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--orig", required=True)
    ap.add_argument("--up", required=True)
    ap.add_argument("--dst", required=True)
    args = ap.parse_args()
    orig, up, dst = pathlib.Path(args.orig), pathlib.Path(args.up), pathlib.Path(args.dst)
    dst.mkdir(parents=True, exist_ok=True)
    rows = [r for r in csv.DictReader(open(orig / "index.csv")) if r.get("image_hash")]
    wgt = WGT.cuda()
    t0, n = time.time(), 0
    for r in rows:
        o_path, u_path = orig / r["file"], up / r["file"]
        out = dst / ("%s_%sx%s_i.png" % (r["image_hash"], r["width"], r["height"]))
        if out.exists() or not u_path.exists():
            continue
        o = Image.open(o_path)
        if o.mode != "P":
            continue
        ix = np.asarray(o)
        pal = np.array(o.getpalette()[:768], np.float32).reshape(-1, 3)
        trns = o.info.get("transparency")
        alpha = np.frombuffer(trns, np.uint8).astype(np.float32) if isinstance(trns, bytes) else np.full(256, 255, np.float32)
        used = np.unique(ix)
        cols = torch.from_numpy(np.concatenate([pal[used], alpha[used, None]], 1)).cuda()     # (k, 4)
        px = torch.from_numpy(np.asarray(Image.open(u_path).convert("RGBA")).astype(np.float32)).cuda()
        H, W = px.shape[:2]
        flat = px.reshape(-1, 4)
        best = torch.empty(flat.shape[0], dtype=torch.long, device="cuda")
        for s in range(0, flat.shape[0], 1 << 18):
            c = flat[s:s + (1 << 18)]
            d = (((c[:, None, :] - cols[None]) ** 2) * wgt).sum(-1)
            best[s:s + len(c)] = d.argmin(1)
        res = torch.from_numpy(used).cuda()[best].to(torch.uint8).reshape(H, W).cpu().numpy()
        img = Image.fromarray(res, "P")
        img.putpalette(o.getpalette())
        tmp = out.with_suffix(".tmp.png")
        img.save(tmp, transparency=bytes(alpha.astype(np.uint8)))
        os.replace(tmp, out)
        n += 1
        if n % 100 == 0:
            print(f"{n} palette-following files, {time.time() - t0:.0f}s", flush=True)
    print(f"done: {n} palette-following files in {time.time() - t0:.0f}s")


if __name__ == "__main__":
    main()
