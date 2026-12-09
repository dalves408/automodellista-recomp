"""8x hand-tuned replacements for a few textures, without an AI model (numpy, Pillow, OpenCV).

    python tools/textures/hud_upscale.py crisp <in.png> <out.png> [--scale 8] [--outline 1.25]
    python tools/textures/hud_upscale.py soft  <in.png> <out.png> [--scale 8] [--blur 0.4]

The input is an original texture as the extractor names it (work/textures_all); the output keeps that name, so
the pack loader matches it (texconv it to BC7 DDS for the pack, as run_full.ps1 does).

crisp -- HUD art with a 1-bit cut-out (tach, gear arcs, countdown digits, speed digits):
  * the cut-out's outline is rebuilt as a smooth curve: the mask is blurred a little, scaled up and hardened back
    to about one pixel of anti-aliasing at the new size;
  * colours are grouped (near colours share a group); each group's coverage is scaled up and the strongest group
    wins each pixel, so edges between colours come out sharp and smooth while gradients inside a group stay
    smooth;
  * a light rim along the cut-out's edge (the white line the art draws around shapes, with the grey pixels it was
    anti-aliased to against black) is drawn again as an even white band --outline original pixels wide, so it
    no longer reads as a broken grey-and-white line;
  * the colour under transparent pixels is the nearest visible colour, so filtering adds no dark fringe.

soft -- glows with soft alpha (the sun's rays): colour and alpha scaled up together (premultiplied), then a
  gaussian of --blur original pixels takes out the 8-bit steps of the fade.
"""
import argparse
import numpy as np
import cv2
from PIL import Image


def up(ch, s):
    h, w = ch.shape
    return cv2.resize(ch.astype(np.float32), (w * s, h * s), interpolation=cv2.INTER_CUBIC)


def blur(ch, sigma):
    return cv2.GaussianBlur(ch.astype(np.float32), (0, 0), sigma, borderType=cv2.BORDER_REPLICATE) if sigma > 0 else ch


def smoothstep(e0, e1, x):
    t = np.clip((x - e0) / (e1 - e0), 0, 1)
    return t * t * (3 - 2 * t)


def nearest_fill(rgb, keep):
    """rgb where keep, else the colour of the nearest kept pixel."""
    if keep.all() or not keep.any():
        return rgb
    _, lab = cv2.distanceTransformWithLabels((~keep).astype(np.uint8), cv2.DIST_L2, 5,
                                             labelType=cv2.DIST_LABEL_PIXEL)
    ys, xs = np.nonzero(keep)
    # labels of kept pixels, in the order distanceTransformWithLabels numbers them (row-major zeros)
    src = np.zeros(lab.max() + 1, dtype=np.int64)
    src[lab[keep]] = np.arange(len(ys))
    idx = src[lab]
    out = rgb.copy()
    out[~keep] = rgb[ys[idx[~keep]], xs[idx[~keep]]]
    return out


def groups(rgb, opaque, thresh=40.0):
    """Greedy colour groups: each colour joins the first (most common) seed within thresh."""
    cols, inv, cnt = np.unique(rgb[opaque].reshape(-1, 3), axis=0, return_inverse=True, return_counts=True)
    order = np.argsort(-cnt)
    seeds, gid = [], np.zeros(len(cols), dtype=np.int32)
    for k in order:
        c = cols[k].astype(float)
        for g, sc in enumerate(seeds):
            if np.sqrt(((c - sc) ** 2).sum()) < thresh:
                gid[k] = g
                break
        else:
            gid[k] = len(seeds)
            seeds.append(c)
    lab = np.full(opaque.shape, -1, dtype=np.int32)
    lab[opaque] = gid[inv.ravel()]
    return lab, len(seeds)


def crisp(src, s, outline_px, edge_sigma=0.9, detail=None):
    a = src[..., 3] / 255.0
    rgb = src[..., :3].astype(np.float32)
    opaque = a > 0.5
    H, W = a.shape

    # the light rim: opaque pixels within ~2 px of the cut-out's edge that are light and unsaturated
    inside = cv2.distanceTransform(opaque.astype(np.uint8), cv2.DIST_L2, 3)
    mx, mn = rgb.max(2), rgb.min(2)
    light = (mx > 110) & (mx - mn < 60)
    rim = opaque & (inside <= 2.0) & light
    edge = opaque & (inside <= 1.0)
    # where along the edge there is a rim: the outermost pixel itself light or grey (the white line's
    # anti-aliasing against black) with a light pixel within 1 px -- not a dark outline around light text
    rim_near = cv2.dilate(rim.astype(np.uint8), np.ones((3, 3), np.uint8)) > 0
    greyish = (mx > 90) & (mx - mn < 60)
    has_rim = (edge & greyish & rim_near).astype(np.float32)
    # a shape whose edge is mostly rim gets the rim all the way round, so the new band is even
    n_cc, cc = cv2.connectedComponents(opaque.astype(np.uint8), connectivity=8)
    e_cnt = np.bincount(cc[edge], minlength=n_cc)
    r_cnt = np.bincount(cc[has_rim > 0], minlength=n_cc)
    rimmed = (r_cnt > 0.5 * np.maximum(e_cnt, 1))
    # ... and only an outlined shape: one with an inside (over 2 px from the edge) mostly not light. A shape
    # light all through (the speed display's cream segments, white text) has no line to draw again.
    core = opaque & (inside > 2.0)
    c_cnt = np.bincount(cc[core], minlength=n_cc)
    c_light = np.bincount(cc[core & light], minlength=n_cc)
    rimmed &= (c_cnt > 0) & (c_light < 0.5 * np.maximum(c_cnt, 1))
    rimmed[0] = False
    shape_rim = rimmed[cc] & opaque
    rim_col = np.percentile(rgb[rim], 90, axis=0) if rim.any() else np.array([255, 255, 255], np.float32)

    # interior colours without the rim (the rim is drawn again below)
    keep = opaque & ~(rim & (has_rim > 0) | (rim_near & edge))
    keep |= opaque & ~cv2.dilate(has_rim.astype(np.uint8), np.ones((5, 5), np.uint8)).astype(bool)
    base = nearest_fill(rgb, keep if keep.any() else opaque)

    if detail is not None:
        # the colours from a finer upscale (the AI pack's 4x), taken to this size; the edge and rim are still ours
        dh = cv2.resize(detail[..., :3].astype(np.float32), (W * s, H * s), interpolation=cv2.INTER_CUBIC)
        da = cv2.resize(detail[..., 3].astype(np.float32), (W * s, H * s), interpolation=cv2.INTER_LINEAR)
        out = nearest_fill(np.clip(dh, 0, 255), da > 200)    # its edge pixels and beyond: the nearest solid colour
        lab, n = None, 0
    else:
        # sharp, smooth colour groups
        lab, n = groups(base.astype(np.uint8), np.ones_like(opaque))
        out = np.zeros((H * s, W * s, 3), np.float32)
    best = np.full((H * s, W * s), -1.0, np.float32)
    for g in range(n):
        m = (lab == g).astype(np.float32)
        wm = up(blur(m, 0.5), s)
        wc = np.stack([up(blur(base[..., c] * m, 0.5), s) for c in range(3)], 2)
        col = wc / np.maximum(wm, 1e-4)[..., None]
        win = wm > best
        best[win] = wm[win]
        out[win] = col[win]

    # the cut-out, smooth and hard
    A = smoothstep(0.5 - 0.5 / s * 1.5, 0.5 + 0.5 / s * 1.5, up(blur(a, edge_sigma), s))

    # the rim again: an even band outline_px original pixels wide inside the edge
    if has_rim.any():
        inside_hi = cv2.distanceTransform((A > 0.5).astype(np.uint8), cv2.DIST_L2, 5)
        band = 1.0 - smoothstep(outline_px * s - 1.0, outline_px * s + 1.0, inside_hi)
        # the shape it belongs to has a rim (dilated so the band reaches the new, smoothed edge)
        present = up(blur(cv2.dilate(shape_rim.astype(np.uint8), np.ones((3, 3), np.uint8)).astype(np.float32), 0.5), s)
        present = smoothstep(0.3, 0.6, present)
        t = (band * present)[..., None]
        out = out * (1 - t) + rim_col[None, None, :] * t

    out = np.clip(out, 0, 255)
    vis = A > 0.02
    out = nearest_fill(out, vis) if vis.any() else out
    return np.dstack([out, A * 255.0])


def soft(src, s, sigma):
    im = src / 255.0
    a = im[..., 3:4]
    pm = np.concatenate([im[..., :3] * a, a], 2)
    o = np.clip(np.stack([blur(up(pm[..., c], s), s * sigma) for c in range(4)], 2), 0, 1)
    A = o[..., 3:4]
    rgb = np.where(A > 1e-4, o[..., :3] / np.maximum(A, 1e-4), 0)
    res = np.concatenate([np.clip(rgb, 0, 1), A], 2)
    res[..., 3][res[..., 3] < 0.5 / 255] = 0
    return res * 255.0


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('mode', choices=['crisp', 'soft'])
    ap.add_argument('src')
    ap.add_argument('dst')
    ap.add_argument('--scale', type=int, default=8)
    ap.add_argument('--outline', type=float, default=1.25)
    ap.add_argument('--blur', type=float, default=0.4)
    ap.add_argument('--detail', help='crisp: a finer upscale of the same texture (the 4x pack file) to take the colours from')
    ap.add_argument('--edge', type=float, default=0.9, help='crisp: how much the cut-out outline is smoothed (original pixels)')
    a = ap.parse_args()
    src = np.asarray(Image.open(a.src).convert('RGBA')).astype(np.float32)
    detail = np.asarray(Image.open(a.detail).convert('RGBA')).astype(np.float32) if a.detail else None
    res = crisp(src, a.scale, a.outline, a.edge, detail) if a.mode == 'crisp' else soft(src, a.scale, a.blur)
    Image.fromarray((np.clip(res, 0, 255) + 0.5).astype(np.uint8), 'RGBA').save(a.dst)


if __name__ == '__main__':
    main()
