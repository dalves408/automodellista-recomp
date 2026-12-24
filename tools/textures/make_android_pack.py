#!/usr/bin/env python3
"""The hi-res texture pack for Android: the PC pack's BC7 .dds files as ASTC.

Phone and tablet GPUs do not read the BC formats, and unpacked (32-bit) the pack would take four to nine times the
memory and bandwidth. Each BC7 file becomes a .dds of the same name holding ASTC blocks (DXGI's numbers for them: 134 is
4x4, 150 is 6x6), with its mip levels made as src/am_texpack.c makes a PNG's: a box filter, colour weighted by alpha.
Every other file (the "_i" indexed PNGs) is copied as it is.

    make_android_pack.py <PC textures folder> <output folder> [--block 6x6] [--quality medium] [--jobs N]

Needs Pillow, numpy and astcenc (Ubuntu: python3-pil python3-numpy astcenc). Files already converted are skipped.
"""
import argparse, os, shutil, struct, subprocess, sys, tempfile
from concurrent.futures import ProcessPoolExecutor

import numpy as np
from PIL import Image

DXGI = {'4x4': 134, '5x5': 142, '6x6': 150, '8x8': 162}


def levels(a):
    """a: H x W x 4 uint8. The mip chain, a itself first."""
    out = [a]
    while a.shape[0] > 1 or a.shape[1] > 1:
        h, w = a.shape[:2]
        nh, nw = max(h // 2, 1), max(w // 2, 1)
        y0, x0 = np.minimum(np.arange(nh) * 2, h - 1), np.minimum(np.arange(nw) * 2, w - 1)
        y1, x1 = np.minimum(y0 + 1, h - 1), np.minimum(x0 + 1, w - 1)
        q = np.stack([a[y0][:, x0], a[y0][:, x1], a[y1][:, x0], a[y1][:, x1]]).astype(np.uint32)
        al = q[..., 3:4]
        s = al.sum(0)
        rgb = np.where(s > 0, ((q[..., :3] * al).sum(0) + s // 2) // np.maximum(s, 1), (q[..., :3].sum(0) + 2) // 4)
        a = np.concatenate([rgb, (s + 2) // 4], 2).astype(np.uint8)
        out.append(a)
    return out


def convert(job):
    src, dst, block, quality = job
    if os.path.exists(dst):
        return 0
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    if not src.lower().endswith('.dds'):
        shutil.copyfile(src, dst + '.tmp')
        os.replace(dst + '.tmp', dst)
        return os.path.getsize(dst)
    im = np.asarray(Image.open(src).convert('RGBA'))
    chain = levels(im)
    data = []
    with tempfile.TemporaryDirectory(dir='/dev/shm' if os.path.isdir('/dev/shm') else None) as t:
        for a in chain:
            Image.fromarray(a, 'RGBA').save(t + '/a.tga')
            subprocess.run(['astcenc', '-cl', t + '/a.tga', t + '/a.astc', block, '-' + quality, '-j', '1', '-silent'],
                           check=True, stdout=subprocess.DEVNULL)
            with open(t + '/a.astc', 'rb') as f:
                data.append(f.read()[16:])          # after the .astc header
    h, w = im.shape[:2]
    hdr = [124, 0x1 | 0x2 | 0x4 | 0x1000 | 0x20000 | 0x80000, h, w, len(data[0]), 0, len(chain)] + [0] * 11
    hdr += [32, 4, struct.unpack('<I', b'DX10')[0], 0, 0, 0, 0, 0] + [0x401008, 0, 0, 0, 0]
    with open(dst + '.tmp', 'wb') as f:
        f.write(b'DDS ' + struct.pack('<31I', *hdr) + struct.pack('<5I', DXGI[block], 3, 0, 1, 0) + b''.join(data))
    os.replace(dst + '.tmp', dst)
    return os.path.getsize(dst)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('src')
    ap.add_argument('dst')
    ap.add_argument('--block', default='6x6', choices=sorted(DXGI))
    ap.add_argument('--quality', default='medium', choices=['fastest', 'fast', 'medium', 'thorough'])
    ap.add_argument('--jobs', type=int, default=os.cpu_count())
    a = ap.parse_args()
    jobs = []
    for r, _, fs in os.walk(a.src):
        for f in sorted(fs):
            if f.lower().endswith(('.dds', '.png')):
                p = os.path.join(r, f)
                jobs.append((p, os.path.join(a.dst, os.path.relpath(p, a.src)), a.block, a.quality))
    total = 0
    with ProcessPoolExecutor(a.jobs) as ex:
        for n, size in enumerate(ex.map(convert, jobs, chunksize=4), 1):
            total += size
            if n % 200 == 0 or n == len(jobs):
                print(f'{n}/{len(jobs)} files, {total >> 20} MB', flush=True)


if __name__ == '__main__':
    sys.exit(main())
