"""Writes manifest.h for am_import: every file on the player's Auto Modellista disc, with its size and SHA-256.

    python tools/installer/gen_manifest.py <disc image or extracted folder> [--out tools/installer/manifest.h]

Only paths, sizes and hashes go into manifest.h, never any of the disc's content. The importer copies exactly these
files and checks each one as it copies, so a damaged or different dump is refused before the game is set up.
"""
import argparse
import hashlib
import struct
import sys
from pathlib import Path

SECTOR = 2048
OFFSETS = (0, 0x18300000, 0x0FD90000, 0x02080000)   # plain XISO, then the Redump game partitions (XGD3, 2, 1)


def walk_image(path):
    f = open(path, 'rb')
    for base in OFFSETS:
        f.seek(base + 32 * SECTOR)
        v = f.read(28)
        if v[:20] == b'MICROSOFT*XBOX*MEDIA':
            break
    else:
        sys.exit('not an Xbox disc image')
    root, root_size = struct.unpack_from('<II', v, 20)
    out = []

    def walk_dir(sector, size, prefix):
        f.seek(base + sector * SECTOR)
        d = f.read(size)
        stack = [0]
        seen = set()
        while stack:
            pos = stack.pop()
            if pos in seen or pos + 14 > len(d):
                continue
            seen.add(pos)
            left, right, s, sz, attr, nl = struct.unpack_from('<HHIIBB', d, pos)
            if left == 0xFFFF:
                continue
            name = d[pos + 14:pos + 14 + nl].decode('latin-1')
            if left:
                stack.append(left * 4)
            if right:
                stack.append(right * 4)
            rel = prefix + name
            if attr & 0x10:
                if sz:
                    walk_dir(s, sz, rel + '/')
            else:
                out.append((rel, s, sz))

    walk_dir(root, root_size, '')
    files = []
    for rel, s, sz in sorted(out, key=lambda t: t[0].lower()):
        f.seek(base + s * SECTOR)
        h = hashlib.sha256()
        left = sz
        while left:
            b = f.read(min(left, 1 << 20))
            if not b:
                sys.exit('image truncated at ' + rel)
            h.update(b)
            left -= len(b)
        files.append((rel, sz, h.hexdigest()))
    return files


def walk_folder(path):
    root = Path(path)
    files = []
    for p in sorted(root.rglob('*'), key=lambda q: str(q).lower()):
        if p.is_file():
            files.append((p.relative_to(root).as_posix(), p.stat().st_size, hashlib.sha256(p.read_bytes()).hexdigest()))
    return files


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('source')
    ap.add_argument('--out', default=str(Path(__file__).with_name('manifest.h')))
    ap.add_argument('--list', action='store_true', help='print the files and stop')
    a = ap.parse_args()
    files = walk_folder(a.source) if Path(a.source).is_dir() else walk_image(a.source)
    if a.list:
        for rel, sz, h in files:
            print(f'{sz:>12} {h[:16]} {rel}')
        print(len(files), 'files,', sum(s for _, s, _ in files), 'bytes')
        return
    lines = ['/* The Auto Modellista (USA) disc\'s files: path, size, SHA-256. Written by tools/installer/gen_manifest.py',
             ' * from the disc; only these values, none of the disc\'s content. */',
             '#ifndef AM_MANIFEST_H', '#define AM_MANIFEST_H',
             'typedef struct { const char *path; unsigned long long size; unsigned char sha256[32]; } ManifestEntry;',
             f'#define MANIFEST_COUNT {len(files)}',
             f'#define MANIFEST_BYTES {sum(s for _, s, _ in files)}ULL',
             'static const ManifestEntry MANIFEST[MANIFEST_COUNT] = {']
    for rel, sz, h in files:
        hb = ','.join('0x' + h[i:i + 2] for i in range(0, 64, 2))
        lines.append(f'    {{ "{rel}", {sz}ULL, {{ {hb} }} }},')
    lines += ['};', '#endif', '']
    Path(a.out).write_text('\n'.join(lines), encoding='ascii')
    print(f'{a.out}: {len(files)} files, {sum(s for _, s, _ in files)} bytes')


if __name__ == '__main__':
    main()
