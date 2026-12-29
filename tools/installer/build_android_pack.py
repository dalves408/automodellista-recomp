"""Packs the Android texture pack (tools/textures/make_android_pack.py's output) into the one file the app downloads.

    python tools/installer/build_android_pack.py <the converted folder> --revision 3 [--out <folder>]

A plain .zip with a .bin extension: the app unpacks it with Android's own code, a file at a time. Only the files the game
can match are packed, then manifest.txt ("<sha256> <bytes> <path>" a line) last. Output: texture-android-01.bin and its
line in SHA256SUMS-android.txt in out/texture-release/revision-<n>, and android/app/assets/texture_pack.txt with what the
app checks it against (the address, size and SHA-256). The file goes on the textures-<n> release beside the PC pack's.
"""
import argparse
import hashlib
import re
import zipfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
REPO = 'dalves408/automodellista-recomp'
HASH_NAME = re.compile(r'^[0-9a-fA-F]{16}_\d+x\d+.*\.(dds|png)$')
LIMIT = 2_000_000_000               # GitHub's per-asset ceiling is 2 GiB
NAME = 'texture-android-01.bin'
PINS = ROOT / 'android' / 'app' / 'assets' / 'texture_pack.txt'


def sha256(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for block in iter(lambda: f.read(1 << 20), b''):
            h.update(block)
    return h.hexdigest()


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('source', type=Path)
    ap.add_argument('--revision', type=int, required=True)
    ap.add_argument('--out', type=Path)
    a = ap.parse_args()
    out = a.out or ROOT / 'out' / 'texture-release' / f'revision-{a.revision}'
    out.mkdir(parents=True, exist_ok=True)
    files = sorted((p.relative_to(a.source).as_posix(), p) for p in a.source.rglob('*')
                   if p.is_file() and HASH_NAME.match(p.name))
    if not files:
        raise SystemExit(f'no textures in {a.source}')
    with ThreadPoolExecutor() as ex:
        entries = [(h, p.stat().st_size, rel) for h, (rel, p) in zip(ex.map(lambda f: sha256(f[1]), files), files)]
    manifest = ''.join(f'{h} {n} {rel}\n' for h, n, rel in entries).encode('ascii')

    def info(rel, how):
        z = zipfile.ZipInfo(rel, (2026, 1, 1, 0, 0, 0))     # the same pack gives the same file
        z.compress_type = how
        z.external_attr = 0o644 << 16
        return z
    path = out / NAME
    with zipfile.ZipFile(path, 'w', compresslevel=9) as z:
        for rel, p in files:                                # a PNG is compressed already
            z.writestr(info(rel, zipfile.ZIP_STORED if rel.endswith('.png') else zipfile.ZIP_DEFLATED),
                       p.read_bytes(), compresslevel=9)
        z.writestr(info('manifest.txt', zipfile.ZIP_DEFLATED), manifest, compresslevel=9)
    size = path.stat().st_size
    if size >= LIMIT:
        raise SystemExit(f'{size:,} bytes: too big for one release file')
    with zipfile.ZipFile(path) as z:                        # it must give back exactly what went in
        for h, n, rel in entries:
            if hashlib.sha256(z.read(rel)).hexdigest() != h:
                raise SystemExit(f'{rel} did not survive the round trip')
    digest = sha256(path)
    (out / 'SHA256SUMS-android.txt').write_text(f'{digest}  {NAME}\n', encoding='ascii', newline='\n')
    old = {}
    if PINS.is_file():
        old = dict(x.split('=', 1) for x in PINS.read_text(encoding='ascii').splitlines() if '=' in x and x[0] != '#')
    man = hashlib.sha256(manifest).hexdigest()
    older = [x for x in old.get('older', '').split(';') if x]   # earlier packs of ours, which the app may delete
    if old.get('manifest_sha256') not in (None, man, *older):
        older.append(old['manifest_sha256'])
    PINS.parent.mkdir(parents=True, exist_ok=True)
    PINS.write_text('# The Android hi-res texture pack the app downloads (TextureJob.java). Written by\n'
                    '# tools/installer/build_android_pack.py; do not edit by hand.\n'
                    f'revision={a.revision}\n'
                    f'url=https://github.com/{REPO}/releases/download/textures-{a.revision}/{NAME}\n'
                    f'bytes={size}\nsha256={digest}\nmanifest_sha256={man}\nfiles={len(entries)}\n'
                    f'extracted_bytes={sum(n for _, n, _ in entries) + len(manifest)}\nolder={";".join(older)}\n',
                    encoding='ascii', newline='\n')
    print(PINS.read_text(encoding='ascii'))


if __name__ == '__main__':
    main()
