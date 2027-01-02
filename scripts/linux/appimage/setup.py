#!/usr/bin/env python3
"""Auto Modellista Recomp Setup for Linux: the window the AppImage opens when no game files are installed yet.

One AppImage is both Setup and the game: opened from a folder that holds an installed game it plays; opened
anywhere else (or with --setup) it opens this window, which installs into a folder the player chooses and puts a
copy of the AppImage there. Everything the game writes (saves, settings, logs, textures, music) stays in that folder.
Opened with --setup on an installed folder it repairs and changes it: the game files are checked again, the hi-res
texture pack can be added and the menu entries are made again.

Headless (no window, for scripts and SSH):
    AutoModellista-Recomp-*.AppImage --install <folder> [--iso <disc image or folder>] [--no-menu] [--textures]
                                    [--keep-downloads]
Progress is printed as "[SETUP] NN% text" lines; exit 0 once the game files are ready, 1 on failure.
The window: exit 2 when no window can be opened (AppRun then installs headless).

The disc is found by itself: the one named with --iso (AM_GAME_ISO), else an .iso / .xiso, or a folder with the
disc's files (default.xbe), beside the AppImage, in the folder it was started from, or in the install folder.
"""
import argparse
import configparser
import hashlib
import os
from pathlib import Path
import queue
import re
import shutil
import struct
import subprocess
import sys
import threading
import time
import urllib.error
import urllib.request
import zlib

ROOT = Path(__file__).resolve().parent                 # <AppDir>/usr/share/automodellista-recomp
BIN = ROOT.parents[1] / 'bin'                           # <AppDir>/usr/bin: the game, Config, am_import, 7zz
APPDIR = ROOT.parents[2]
KEY = 'automodellista-recomp'                           # menu entry and icon names
IMAGE_NAME = 'AutoModellista-Recomp.AppImage'           # the copy Setup puts in the install folder
# RecompLauncher manages its own installs: run from it, Setup copies no AppImage and makes no menu entries or
# Steam shortcuts (it only sets up the game files and the texture pack).
LAUNCHER = os.environ.get('RECOMPLAUNCHER') == '1'
DEFAULT_FOLDER = Path.home() / 'Games' / 'Auto Modellista Recomp'
TITLE = 'Auto Modellista Recomp Setup'
GAME = 'Auto Modellista'
REPO = 'https://github.com/dalves408/automodellista-recomp'
ICON = ROOT / 'icon.png'                                # the 1024 px app icon
STEAM_ART = ROOT / 'steam'                              # Steam library pictures: portrait, wide, hero, logo
VERSION = (ROOT / 'version').read_text().strip() if (ROOT / 'version').is_file() else ''

# The supported disc (tools/installer/manifest.h): its game program's size and all its files' bytes. am_import
# checks every file's size and SHA-256 when it copies; Setup only looks at default.xbe's size to recognise the disc.
XBE_SIZE = 4235264
GAME_BYTES = 1614430060
DISC_EXT = ('.iso', '.xiso')
SECTOR = 2048
MAGIC = b'MICROSOFT*XBOX*MEDIA'
BASES = (0, 0x18300000, 0xFD90000, 0x2080000)          # plain XISO, then the full images' game partition (am_import's)


def _textures():
    """The hi-res texture pack's pins (texture_payload.iss, written by tools/installer/build_texture_pack.py: the
    same parts the Windows Setup and install-textures.sh download). None when it is not bundled."""
    try:
        text = (ROOT / 'texture_payload.iss').read_text(encoding='utf-8', errors='replace').replace('\r', '')
    except OSError:
        return None
    d = {}
    for k, v in re.findall(r'^#define[ \t]+(\w+)[ \t]+(.*?)[ \t]*$', text, re.M):
        d.setdefault(k, v.strip().strip('"'))
    try:
        parts = [dict(url=d['TextureURL%d' % i], sha256=d['TextureSHA256%d' % i].lower(),
                      bytes=int(d['TextureBytes%d' % i]), name='texture-%02d.bin' % i)
                 for i in range(1, int(d['TexturePartCount']) + 1)]
        t = dict(version=d['TextureVersion'], parts=parts, download=sum(p['bytes'] for p in parts),
                 unpacked=int(d['TextureExtractedBytes']), manifest=d['TextureManifestSHA256'].lower(),
                 count=int(d.get('TextureFileCount') or 0), patch=None)
        if d.get('TexturePatchURL') and d.get('TextureBaseManifestSHA256'):
            t['patch'] = dict(url=d['TexturePatchURL'], sha256=d['TexturePatchSHA256'].lower(),
                              bytes=int(d['TexturePatchBytes']),
                              name=d.get('TexturePatchName') or d['TexturePatchURL'].rsplit('/', 1)[-1],
                              unpacked=int(d.get('TexturePatchExtractedBytes') or 0),
                              base=d['TextureBaseManifestSHA256'].lower(), older=d.get('TexturePatchFrom', ''))
        return t if parts else None
    except (KeyError, ValueError):
        return None


TEXTURES = _textures()


# ---------------------------------------------------------------------------------------------------------------
# The disc: an Xbox disc image (XDVDFS) or a folder of its files. Only default.xbe is looked at here.
# ---------------------------------------------------------------------------------------------------------------
def _find_ci(folder, name):
    p = folder / name
    if p.exists():
        return p
    try:
        return next((e for e in folder.iterdir() if e.name.lower() == name.lower()), None)
    except OSError:
        return None


def _folder_xbe(folder):
    """default.xbe of a folder holding the disc's files: in it or in one of its folders (as am_import looks)."""
    x = _find_ci(folder, 'default.xbe')
    if x and x.is_file():
        return x
    try:
        for sub in sorted(folder.iterdir()):
            if sub.is_dir() and not sub.name.startswith('.'):
                x = _find_ci(sub, 'default.xbe')
                if x and x.is_file():
                    return x
    except OSError:
        pass
    return None


def _image_xbe_size(path):
    """default.xbe's size in an Xbox disc image (None: not on it). Raises ValueError: not an Xbox disc image."""
    with open(path, 'rb') as f:
        length = os.fstat(f.fileno()).st_size

        def read(offset, size):
            if offset < 0 or offset + size > length:
                raise ValueError('cut short')
            f.seek(offset)
            data = f.read(size)
            if len(data) != size:
                raise ValueError('cut short')
            return data
        base = next((b for b in BASES if b + 32 * SECTOR + 28 <= length and read(b + 32 * SECTOR, 20) == MAGIC),
                    None)
        if base is None:
            raise ValueError('not an Xbox disc image')
        sector, size = struct.unpack('<II', read(base + 32 * SECTOR + 20, 8))
        if not size or size > 16 << 20:
            return None
        data = read(base + sector * SECTOR, size)
        pending, seen = [0], set()
        while pending:                      # the root folder's binary tree of entries
            pos = pending.pop()
            if pos in seen or pos + 14 > size:
                continue
            seen.add(pos)
            left, right, _, count, attrs, nlen = struct.unpack_from('<HHIIBB', data, pos)
            if left == 0xFFFF:
                continue
            if data[pos + 14:pos + 14 + nlen].decode('ascii', 'replace').lower() == 'default.xbe' and \
                    not attrs & 0x10:
                return count
            pending.extend(link * 4 for link in (left, right) if link)
    return None


def check_disc(source):
    """Raises ValueError (in words) unless source looks like the supported disc; returns 'disc image' or 'folder'.
    am_import checks every file when it copies; this only catches the wrong file early."""
    p = Path(source).expanduser()
    name = p.name or str(p)
    if p.is_dir():
        if p.joinpath('.am-prepared').exists():
            raise ValueError(name + ' is an installed game folder, not the disc. Choose your disc image or a folder '
                             'with the disc\'s files.')
        x = _folder_xbe(p)
        if not x:
            raise ValueError('No default.xbe was found in ' + name + ': it is not the ' + GAME + ' game disc.')
        size, kind = x.stat().st_size, 'folder'
    elif p.is_file():
        try:
            size = _image_xbe_size(p)
        except ValueError:
            raise ValueError(name + ' is not an Xbox disc image. Choose your ' + GAME + ' disc image (.iso, .xiso) '
                             'or a folder with the disc\'s files.') from None
        except OSError as exc:
            raise ValueError(name + ' could not be read: ' + (exc.strerror or str(exc))) from None
        if size is None:
            raise ValueError('No default.xbe was found on ' + name + ': it is not the ' + GAME + ' game disc.')
        kind = 'disc image'
    else:
        raise ValueError(str(p) + ' was not found.')
    if size != XBE_SIZE:
        raise ValueError(name + ' is not the supported ' + GAME + ' disc (USA, Japan): its game program '
                         '(default.xbe) is %d bytes, the retail disc\'s is %d. Use a clean dump of the disc, with no '
                         'title update or other patch.' % (size, XBE_SIZE))
    return kind


def identify(source):
    try:
        check_disc(source)
        return True
    except (OSError, ValueError):
        return False


def running_image():
    image = os.environ.get('APPIMAGE')
    return Path(image).resolve() if image and Path(image).is_file() else None


def unpacked_folder():
    """The folder this runs from when it is not an AppImage file (the Linux tar.gz unpacked by hand): the game is
    installed into that same folder and its AppRun starts it. None for an AppImage."""
    if running_image() or not (APPDIR / 'AppRun').is_file() or not os.access(APPDIR, os.W_OK):
        return None
    return APPDIR


def disc_folders(dest=None):
    """Where the disc is looked for: beside the AppImage, the folder it was started from, the install folder."""
    out = []
    image = running_image()
    for d in (image.parent if image else None, os.environ.get('OWD'), os.getcwd(), dest):
        try:
            if d and Path(d).is_dir() and Path(d).resolve() not in out:
                out.append(Path(d).resolve())
        except OSError:
            continue
    return out


def find_disc(dest=None):
    """The disc named with --iso, else the first disc image, then folder with the disc's files, in disc_folders()."""
    named = os.environ.get('AM_GAME_ISO')
    if named:
        return named
    skip = Path(dest).resolve() / 'game' if dest else None
    for folder in disc_folders(dest):
        try:
            entries = sorted(folder.iterdir())
        except OSError:
            continue
        images = [p for p in entries if p.suffix.lower() in DISC_EXT and p.is_file()]
        # a folder of the disc's files holds default.xbe itself: this folder, or one of its folders
        folders = [p for p in [folder] + entries if p.is_dir() and not p.name.startswith('.') and
                   (not skip or p.resolve() != skip) and _find_ci(p, 'default.xbe')]
        for p in images + folders:
            if identify(p):
                return str(p)
    return None


def host_env():
    """The environment for programs outside Setup (the game, dialogs, the desktop): without the bundled Python's."""
    env = dict(os.environ)
    for key in ('PYTHONHOME', 'PYTHONNOUSERSITE', 'PYTHONDONTWRITEBYTECODE', 'PYTHONPATH', 'TCL_LIBRARY',
                'TK_LIBRARY', 'LD_PRELOAD'):
        env.pop(key, None)
    original = env.pop('AM_ORIG_LD_LIBRARY_PATH', None)
    if original:
        env['LD_LIBRARY_PATH'] = original
    else:
        env.pop('LD_LIBRARY_PATH', None)
    return env


# ---------------------------------------------------------------------------------------------------------------
# The install folder
# ---------------------------------------------------------------------------------------------------------------
def installed_game(dest):
    xbe = Path(dest) / 'game' / 'default.xbe'
    try:
        return xbe.is_file() and xbe.stat().st_size == XBE_SIZE
    except OSError:
        return False


# what may already be in a folder Setup installs into directly: its own files, the game's, the parts and disc
# images placed beside the AppImage, and the files of the .tar.gz release (an install made with setup.sh)
OWN_NAMES = {'game', 'savedata', 'automodellista.ini', 'music', 'borders', 'textures', 'textures.old', 'automodellista_recomp',
             'automodellista_config', 'am_import', 'setup_insignia', 'libsdl3.so.0', 'setup.sh', 'install-textures.sh',
             'texture_payload.iss', 'icon.png', 'readme.md', 'license.txt', 'third-party-notices.txt',
             'sdl3-license.txt', 'xbox_kernel.log'}


def own_entry(name):
    low = name.lower()
    return low in OWN_NAMES or low.endswith(('.appimage', '.zsync', '.log') + DISC_EXT) or \
        bool(re.fullmatch(r'(game\.(stage|old)-\d+|textures\.previous-\d+|texture-[\w.-]+\.bin(\.partial)?)', low))


def usable_as_is(dest):
    dest = Path(dest)
    if not dest.exists():
        return True
    if not dest.is_dir():
        return False
    image = running_image()
    if image and dest.resolve() == image.parent:
        return True
    try:
        return installed_game(dest) or all(own_entry(e.name) for e in dest.iterdir())
    except OSError:
        return False


def check_destination(dest):
    dest = Path(dest)
    if not dest.is_absolute():
        raise ValueError('Choose a full folder path (starting with /).')
    if dest.exists() and not dest.is_dir():
        raise ValueError('That is a file, not a folder. Choose a folder for the game.')
    if not usable_as_is(dest):
        others = sorted(e.name for e in dest.iterdir() if not own_entry(e.name))
        raise ValueError('This folder already holds other files (' + ', '.join(others[:4]) +
                         (', ...' if len(others) > 4 else '') + ').\n\nChoose an empty folder, the folder this '
                         'AppImage is in, or an Auto Modellista Recomp folder.')
    probe = dest
    while not probe.exists():
        probe = probe.parent
    if not os.access(probe, os.W_OK):
        raise ValueError('Setup cannot write to ' + str(probe) + '. Choose a folder of your own.')


def free_space(dest):
    probe = Path(dest)
    while not probe.exists():
        probe = probe.parent
    return shutil.disk_usage(probe).free


def saves_dir(dest):
    """The game's SaveData folder ([game] saves= in automodellista.ini may move it)."""
    dest, saves = Path(dest), 'SaveData'
    try:
        for line in (dest / 'automodellista.ini').read_text(encoding='utf-8', errors='replace').splitlines():
            m = re.match(r'\s*saves\s*=\s*(.*?)\s*$', line, re.I)
            if m and m.group(1):
                saves = m.group(1)
                break
    except OSError:
        pass
    p = Path(saves).expanduser()
    return p if p.is_absolute() else dest / p


def textures_manifest(dest):
    try:
        return hashlib.sha256((Path(dest) / 'textures' / 'manifest.txt').read_bytes()).hexdigest()
    except OSError:
        return None


def textures_installed(dest):
    """The pinned revision is in dest/textures (its manifest is the pinned one, as install-textures.sh checks)."""
    return bool(TEXTURES) and textures_manifest(dest) == TEXTURES['manifest']


def textures_patchable(dest):
    """The revision the small update applies to is installed: only the update is downloaded."""
    patch = TEXTURES and TEXTURES['patch']
    return bool(patch) and textures_manifest(dest) == patch['base']


def textures_download(dest):
    """Bytes the texture step downloads (parts beside the AppImage or already in the cache count as 0)."""
    if not TEXTURES or textures_installed(dest):
        return 0
    items = [TEXTURES['patch']] if textures_patchable(dest) else TEXTURES['parts']
    image, cache = running_image(), saves_dir(dest) / 'Downloads'
    total = 0
    for it in items:
        here = [image.parent / it['name']] if image else []
        if not any(p.is_file() and p.stat().st_size == it['bytes'] for p in here + [cache / it['name']]):
            partial = cache / (it['name'] + '.partial')      # a download that stopped goes on from there
            total += it['bytes'] - (min(partial.stat().st_size, it['bytes']) if partial.is_file() else 0)
    return total


MUSIC_README = """# Your own music

Put your own songs in this folder to play them in place of the game's music.

Name each song after the music it replaces, then " - " and the name the game shows:

    BGM 01 - Song Name.mp3

- BGM 01 to BGM 15: the race songs, numbered as on the game's select BGM screen.
- main_menu, garage, garage_entry, theater_menu, course_intro, capcom_logo: the other music
  (for example main_menu.mp3).

File types: .mp3, .ogg, .wav or .adx. To get the game's song back, delete or move the file.
The game's own files are never changed.

The full guide (every song's number, loop points, volume):
""" + REPO + """/blob/main/tools/installer/music/README.md
"""


# ---------------------------------------------------------------------------------------------------------------
# The icon: the 1024 px PNG shrunk to 256 px for the menu and Steam (plain Python: no image library needed)
# ---------------------------------------------------------------------------------------------------------------
def _png_rows(data):
    if data[:8] != b'\x89PNG\r\n\x1a\n':
        raise ValueError('not a PNG')
    pos, idat, hdr = 8, [], None
    while pos + 8 <= len(data):
        n, kind = struct.unpack('>I4s', data[pos:pos + 8])
        if kind == b'IHDR':
            hdr = struct.unpack('>IIBBBBB', data[pos + 8:pos + 21])
        elif kind == b'IDAT':
            idat.append(data[pos + 8:pos + 8 + n])
        elif kind == b'IEND':
            break
        pos += 12 + n
    if not hdr or hdr[2] != 8 or hdr[3] not in (2, 6) or hdr[6]:
        raise ValueError('unsupported PNG')
    w, h, bpp = hdr[0], hdr[1], 4 if hdr[3] == 6 else 3
    raw, stride = zlib.decompress(b''.join(idat)), hdr[0] * (4 if hdr[3] == 6 else 3)
    prev, rows = bytearray(stride), []
    for y in range(h):
        f = raw[y * (stride + 1)]
        line = bytearray(raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
        if f == 1:
            for i in range(bpp, stride):
                line[i] = (line[i] + line[i - bpp]) & 255
        elif f == 2:
            line = bytearray((a + b) & 255 for a, b in zip(line, prev))
        elif f == 3:
            for i in range(stride):
                line[i] = (line[i] + ((line[i - bpp] if i >= bpp else 0) + prev[i]) // 2) & 255
        elif f == 4:
            for i in range(stride):
                a = line[i - bpp] if i >= bpp else 0
                b = prev[i]
                c = prev[i - bpp] if i >= bpp else 0
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                line[i] = (line[i] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
        elif f:
            raise ValueError('bad PNG filter')
        prev = line
        if bpp == 3:                                    # as RGBA
            line = bytearray(b''.join(bytes(line[i:i + 3]) + b'\xff' for i in range(0, stride, 3)))
        rows.append(line)
    return w, h, rows


def _png_write(w, h, rows):
    def chunk(kind, body):
        return struct.pack('>I', len(body)) + kind + body + struct.pack('>I', zlib.crc32(kind + body) & 0xffffffff)
    raw = b''.join(b'\0' + bytes(r) for r in rows)
    return b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 6, 0, 0, 0)) + \
        chunk(b'IDAT', zlib.compress(raw, 9)) + chunk(b'IEND', b'')


_ICON_256 = []


def icon_256():
    """The app icon at 256 px (each output pixel the alpha-weighted mean of a block), else the icon as it is."""
    if _ICON_256:
        return _ICON_256[0]
    data = ICON.read_bytes()
    try:
        w, h, rows = _png_rows(data)
        k = w // 256
        if k > 1 and w == h and w % 256 == 0:
            out = []
            for oy in range(256):
                block = rows[oy * k:(oy + 1) * k]
                alpha = [sum(v) for v in zip(*(r[3::4] for r in block))]
                chans = [[sum(v) for v in zip(*([x * a for x, a in zip(r[c::4], r[3::4])] for r in block))]
                         for c in range(3)]
                line = bytearray()
                for ox in range(256):
                    s = slice(ox * k, (ox + 1) * k)
                    a = sum(alpha[s])
                    if a:
                        line += bytes((sum(chans[0][s]) // a, sum(chans[1][s]) // a, sum(chans[2][s]) // a,
                                       a // (k * k)))
                    else:
                        line += b'\0\0\0\0'
                out.append(line)
            data = _png_write(256, 256, out)
    except (ValueError, IndexError, struct.error, zlib.error):
        pass
    _ICON_256.append(data)
    return data


# ---------------------------------------------------------------------------------------------------------------
# Installing
# ---------------------------------------------------------------------------------------------------------------
def _ssl_context():
    """HTTPS with the system's certificates wherever this distribution keeps them."""
    import ssl
    ctx = ssl.create_default_context()
    for f in ('/etc/ssl/certs/ca-certificates.crt', '/etc/pki/tls/certs/ca-bundle.crt', '/etc/ssl/cert.pem',
              '/etc/ssl/ca-bundle.pem', '/etc/pki/ca-trust/extracted/pem/tls-ca-bundle.pem'):
        if os.path.isfile(f):
            try:
                ctx.load_verify_locations(f)
                break
            except (OSError, ssl.SSLError):
                pass
    return ctx


class NeedDisc(ValueError):
    """The installed game files need repairing and no disc was given."""


class Installer:
    def __init__(self):
        self.proc = None
        self.stopped = False
        self.log_file = None

    def log(self, text):
        if self.log_file:
            self.log_file.write(text.rstrip('\n') + '\n')
            self.log_file.flush()

    def stop(self):
        self.stopped = True
        if self.proc and self.proc.poll() is None:
            self.proc.terminate()

    def _check_stop(self, text='Setup was stopped.'):
        if self.stopped:
            raise InterruptedError(text)

    def _run(self, argv, on_text, split=r'\r?\n'):
        """Runs a helper; on_text gets each piece of its output (lines; 7-Zip's progress is drawn with
        backspaces). Returns its exit status."""
        self.log('$ ' + ' '.join(str(a) for a in argv))
        self.proc = subprocess.Popen([str(a) for a in argv], stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                     stdin=subprocess.DEVNULL, env=host_env())
        pending = ''
        try:
            while True:
                block = os.read(self.proc.stdout.fileno(), 65536)
                if not block:
                    break
                pending += block.decode('utf-8', 'replace')
                pieces = re.split(split, pending)
                pending = pieces.pop()
                for piece in pieces:
                    if piece.strip():
                        on_text(piece.strip())
            if pending.strip():
                on_text(pending.strip())
            code = self.proc.wait()
        finally:
            self.proc.stdout.close()
            self.proc = None
        self.log('exit status %d' % code)
        self._check_stop()
        return code

    # ---- the game files: am_import --prepare (each file checked against its pinned size and SHA-256, a staging
    # folder swapped in at the end; a folder already complete is kept as it is) ----
    def install_game(self, dest, source, report, lo, hi):
        tool = BIN / 'am_import'
        if not os.access(tool, os.X_OK):
            raise ValueError('The disc importer (am_import) is missing from this AppImage.')
        had = (dest / 'game').is_dir()
        # with no disc (a repair), am_import still checks the installed files; it needs the disc only to replace one
        src = str(source) if source else str(dest / '.no-disc')
        said = []

        def on_line(line):
            m = re.match(r'progress ([\d.]+) ?(.*)', line)
            if m:
                report(lo + (hi - lo) * min(1.0, float(m.group(1))), m.group(2) or 'Setting up the game files...')
            else:
                self.log(line)
                said.append(line)
        report(lo, ('Setting up the game files from ' + Path(source).name + '...') if source else
               'Checking the game files...')
        code = self._run([tool, '--prepare', src, dest / 'game'], on_line)
        if code == 0:
            return
        reason = next((s for s in reversed(said) if not s.startswith(('ERROR ', 'MISSING ', 'DAMAGED '))), '') or \
            next((s[6:] for s in reversed(said) if s.startswith('ERROR ')), '')
        if not source and code == 2:
            raise NeedDisc('Some of the installed game files are missing or damaged. Select your ' + GAME +
                           ' disc (or the folder with its files) so Setup can repair them.')
        if code == 2 and not reason:
            reason = 'am_import could not start (exit status 2).'
        if not had:
            try:
                (dest / 'game').rmdir()             # an empty folder am_import made
            except OSError:
                pass
        raise ValueError('The game files could not be set up: ' + (reason or 'am_import failed (exit status %d).'
                                                                    % code))

    # ---- the hi-res texture pack: install-textures.sh in Python. Parts beside the AppImage, else a resumable
    # download into SaveData/Downloads, each checked against its pinned size and SHA-256; unpacked with 7-Zip into a
    # staging folder, every texture checked against the pinned manifest before it replaces textures/. When the
    # previous revision is installed only the small update is downloaded and applied. ----
    def _hash(self, path, size, report, lo, hi, text):
        h, done, last = hashlib.sha256(), 0, 0.0
        with open(path, 'rb') as f:
            while True:
                self._check_stop('Setup was stopped. Run it again to go on where it stopped.')
                block = f.read(4 << 20)
                if not block:
                    break
                h.update(block)
                done += len(block)
                if time.monotonic() - last > 0.25:
                    last = time.monotonic()
                    report(lo + (hi - lo) * done / max(1, size), '%s - %d%%' % (text, 100 * done // max(1, size)))
        return h.hexdigest()

    def _good(self, path, item, report, lo, hi, text):
        try:
            if path.stat().st_size != item['bytes']:
                return False
        except OSError:
            return False
        return self._hash(path, item['bytes'], report, lo, hi, text) == item['sha256']

    def _download(self, item, partial, report, lo, hi):
        count = partial.stat().st_size if partial.exists() else 0
        if count > item['bytes']:
            partial.unlink()
            count = 0
        if count == item['bytes']:
            return
        headers = {'User-Agent': 'AutoModellista-Recomp-Linux-Setup', 'Accept-Encoding': 'identity'}
        if count:
            headers['Range'] = 'bytes=%d-' % count
        self.log('download %s from byte %d' % (item['url'], count))
        response = urllib.request.urlopen(urllib.request.Request(item['url'], headers=headers), timeout=30,
                                          context=_ssl_context())
        with response:
            if response.status == 200:
                count = 0
            elif response.status != 206 or not re.fullmatch(r'bytes %d-%d/%d' % (count, item['bytes'] - 1,
                                                                                item['bytes']),
                                                             response.headers.get('Content-Range', '')):
                raise ValueError('The download server answered with the wrong part of the file.')
            start_count, start, last = count, time.monotonic(), 0.0
            with partial.open('ab' if count else 'wb') as out:
                while True:
                    self._check_stop('Setup was stopped. Run it again to go on with the download.')
                    block = response.read(256 * 1024)
                    if not block:
                        break
                    if count + len(block) > item['bytes']:
                        raise ValueError('The download server sent more than the file holds.')
                    out.write(block)
                    count += len(block)
                    now = time.monotonic()
                    if now - last > 0.25 or count == item['bytes']:
                        last = now
                        speed = (count - start_count) / max(0.001, now - start)
                        report(lo + (hi - lo) * count / item['bytes'], 'Downloading %s: %d of %d MB (%.1f MB/s)' % (
                            item['name'], count // 1000000, item['bytes'] // 1000000, speed / 1e6))
        if count != item['bytes']:
            raise ConnectionError('the download stopped at %d of %d bytes' % (count, item['bytes']))

    def _fetch(self, item, cache, report, lo, hi):
        """A checked copy of a part: (path, downloaded into the cache)."""
        image = running_image()
        if image:
            local = image.parent / item['name']
            if local.is_file() and local.stat().st_size == item['bytes']:
                if self._good(local, item, report, lo, hi, 'Checking %s (beside the AppImage)' % item['name']):
                    return local, False
                self.log('%s beside the AppImage is damaged; downloading it instead' % local)
        out, partial = cache / item['name'], cache / (item['name'] + '.partial')
        if out.is_file():
            if self._good(out, item, report, lo, hi, 'Checking %s' % item['name']):
                return out, True
            out.unlink()
        mid = lo + (hi - lo) * 0.85
        for attempt in range(6):
            try:
                self._download(item, partial, report, lo, mid)
                break
            except (OSError, ConnectionError) as exc:
                self._check_stop('Setup was stopped. Run it again to go on with the download.')
                why = getattr(exc, 'reason', None) or exc
                if isinstance(exc, urllib.error.HTTPError) and exc.code < 500 and exc.code != 416 or \
                        getattr(exc, 'errno', None) == 28 or attempt == 5:
                    raise ValueError('%s could not be downloaded (%s).' % (item['name'], why)) from None
                if isinstance(exc, urllib.error.HTTPError) and exc.code == 416:
                    partial.unlink()        # the partial file does not fit the file on the server: start again
                self.log('download: %s; trying again' % why)
                report(None, 'The connection was lost (%s): trying again...' % why)
                for _ in range(30):
                    self._check_stop('Setup was stopped. Run it again to go on with the download.')
                    time.sleep(0.1)
        if not self._good(partial, item, report, mid, hi, 'Checking %s' % item['name']):
            partial.unlink()
            raise ValueError('%s did not match its pinned size and SHA-256; it was deleted. Run Setup again to '
                             'download it again.' % item['name'])
        partial.replace(out)
        return out, True

    def _extract(self, archive, into, report, lo, hi, text):
        """Unpacks with the bundled 7-Zip; when it cannot, with the system's 7-Zip or bsdtar."""
        into.mkdir(parents=True, exist_ok=True)
        tools = []
        bundled = BIN / '7zz'
        for t in ([str(bundled)] if os.access(bundled, os.X_OK) else []) + \
                [shutil.which(n) for n in ('7zz', '7z', '7za', 'bsdtar')]:
            if t and t not in tools:
                tools.append(t)
        if not tools:
            raise ValueError('7-Zip is missing from this AppImage, so the texture pack cannot be unpacked.')
        said = []

        def on_text(piece):
            m = re.match(r'(\d+)%', piece)
            if m:
                report(lo + (hi - lo) * int(m.group(1)) / 100, '%s - %s%%' % (text, m.group(1)))
            elif not piece.startswith('Codec Load Error'):
                said.append(piece)
                self.log(piece)
        report(lo, text + '...')
        for tool in tools:
            del said[:]
            if os.path.basename(tool) == 'bsdtar':
                code = self._run([tool, '-xf', archive, '-C', into], on_text)
            else:
                code = self._run([tool, 'x', '-y', '-bso0', '-bse1', '-bsp1', '-o' + str(into), archive], on_text,
                                 split=r'[\r\n\x08]+')
            if not code:
                return
        raise ValueError('%s could not be unpacked: %s' % (archive.name, ' '.join(
            x for x in said[-3:] if not x.startswith(('0M Scan', 'Scanning'))) or 'exit status %d' % code))

    def _check_manifest(self, folder, report, lo, hi, only=None):
        """Every file the manifest ("<sha256> <bytes> <path>") lists (or the ones in only) is in folder and right."""
        entries = []
        for line in (folder / 'manifest.txt').read_text(encoding='utf-8').splitlines():
            if not line.strip():
                continue
            sha, size, rel = line.split(' ', 2)
            if rel.startswith('/') or '..' in Path(rel).parts:
                raise ValueError('The pack\'s manifest is damaged.')
            if only is None or rel in only:
                entries.append((sha.lower(), int(size), rel))
        if only is not None and len(entries) != len(only):
            raise ValueError('The update holds files its manifest does not list.')
        total, done, last = sum(e[1] for e in entries) or 1, 0, 0.0
        for sha, size, rel in entries:
            p = folder / rel
            if not p.is_file() or p.stat().st_size != size:
                raise ValueError('A texture in the pack is missing or damaged (%s).' % rel)
            h = hashlib.sha256()
            with open(p, 'rb') as f:
                for block in iter(lambda: f.read(4 << 20), b''):
                    self._check_stop()
                    h.update(block)
            if h.hexdigest() != sha:
                raise ValueError('A texture in the pack is damaged (%s).' % rel)
            done += size
            if time.monotonic() - last > 0.25:
                last = time.monotonic()
                report(lo + (hi - lo) * done / total, 'Checking every texture - %d%%' % (100 * done // total))
        return len(entries)

    def install_textures(self, dest, report, lo, hi, keep=False):
        """Installs or updates the pack in dest/textures. Returns notes; raises on failure (the caller warns)."""
        cache = saves_dir(dest) / 'Downloads'
        work = cache / 'extract'
        target = dest / 'textures'
        cache.mkdir(parents=True, exist_ok=True)
        shutil.rmtree(work, ignore_errors=True)
        fetched, notes = [], []
        try:
            if textures_patchable(dest):
                patch = TEXTURES['patch']
                self.log('texture pack revision %s found: updating it to revision %s' % (patch['older'],
                                                                                        TEXTURES['version']))
                arc, cached = self._fetch(patch, cache, report, lo, lo + (hi - lo) * 0.5)
                if cached:
                    fetched.append(arc)
                self._extract(arc, work, report, lo + (hi - lo) * 0.5, lo + (hi - lo) * 0.7, 'Unpacking the update')
                src = work / 'textures'
                if textures_manifest(work) != TEXTURES['manifest']:
                    raise ValueError('The update\'s manifest is not the pinned one.')
                files = sorted(p.relative_to(src).as_posix() for p in src.rglob('*')
                               if p.is_file() and p.relative_to(src).as_posix() != 'manifest.txt')
                # the pack's README.txt is not a texture: the manifest leaves it out
                self._check_manifest(src, report, lo + (hi - lo) * 0.7, lo + (hi - lo) * 0.95,
                                     set(files) - {'README.txt'})
                report(lo + (hi - lo) * 0.96, 'Updating the textures...')
                for rel in files:
                    (target / rel).parent.mkdir(parents=True, exist_ok=True)
                    os.replace(src / rel, target / rel)
                os.replace(src / 'manifest.txt', target / 'manifest.txt')     # last: only now is it this revision
            else:
                parts = TEXTURES['parts']
                span = (hi - lo) * 0.8 / len(parts)
                for i, part in enumerate(parts):
                    a = lo + i * span
                    arc, cached = self._fetch(part, cache, report, a, a + span * 0.7)
                    if cached:
                        fetched.append(arc)
                    self._extract(arc, work, report, a + span * 0.7, a + span,
                                  'Unpacking the texture pack' + (' (part %d of %d)' % (i + 1, len(parts))
                                                                  if len(parts) > 1 else ''))
                src = work / 'textures'
                if textures_manifest(work) != TEXTURES['manifest']:
                    raise ValueError('The pack\'s manifest is not the pinned one.')
                count = self._check_manifest(src, report, lo + (hi - lo) * 0.8, lo + (hi - lo) * 0.98)
                if TEXTURES['count'] and count != TEXTURES['count']:
                    raise ValueError('The pack holds %d textures, not %d.' % (count, TEXTURES['count']))
                report(lo + (hi - lo) * 0.99, 'Putting the textures in place...')
                old = None
                if target.exists() or target.is_symlink():
                    if (target / 'manifest.txt').is_file() or not target.is_dir():   # an official pack: replaced
                        old = dest / 'textures.old'
                        shutil.rmtree(old, ignore_errors=True)
                    else:               # a folder of the player's own: kept aside, never deleted
                        old = dest / ('textures.previous-%d' % os.getpid())
                        notes.append('Your own textures folder was kept as ' + old.name + '.')
                    target.rename(old)
                src.rename(target)
                if old and old.name == 'textures.old':
                    shutil.rmtree(old, ignore_errors=True)
            if not textures_installed(dest):
                raise ValueError('The texture pack was not installed (its manifest is missing or not revision %s).'
                                 % TEXTURES['version'])
        finally:
            shutil.rmtree(work, ignore_errors=True)
        if keep:
            if fetched:
                notes.append('The downloaded texture pack is kept in %s to repair it later without downloading; '
                             'delete it to free %.1f GB.' % (cache, sum(p.stat().st_size for p in fetched) / 1e9))
        else:
            for p in fetched:
                try:
                    p.unlink()
                except OSError:
                    pass
            try:
                cache.rmdir()
            except OSError:
                pass
        return notes

    def install(self, dest, source, menu, report, steam=False, textures=False, keep_downloads=False):
        """source: the disc image or folder to import, or None to keep (check) the installed game files. textures:
        install the hi-res texture pack (unless the pinned revision is there). Returns warnings."""
        dest = Path(dest).expanduser().resolve()
        check_destination(dest)
        reuse = installed_game(dest)
        if not source and not reuse:
            raise ValueError('No ' + GAME + ' disc was given. Name your disc image (or the folder with its files).')
        textures = bool(textures and TEXTURES and not textures_installed(dest))
        need = (0 if reuse else GAME_BYTES) + 100_000_000
        if textures:
            patch = textures_patchable(dest)
            need += textures_download(dest) + (TEXTURES['patch']['unpacked'] if patch else TEXTURES['unpacked'])
        image = None if LAUNCHER else running_image()
        if image and image.parent != dest and not (dest / IMAGE_NAME).is_file():
            need += image.stat().st_size
        if free_space(dest) < need:
            raise ValueError('At least %.1f GB of free space is needed in %s.' % (need / 1e9, dest))
        game_hi = 40 if textures else 90
        logs = saves_dir(dest) / 'logs'
        logs.mkdir(parents=True, exist_ok=True)
        log_path = logs / time.strftime('setup-%Y%m%d-%H%M%S.log')
        self.log_file = log_path.open('w', encoding='utf-8')
        self.log('%s %s: %s' % (TITLE, VERSION, dest))
        warnings = []
        try:
            try:
                self.install_game(dest, source, report, 1, game_hi)
            except ValueError as exc:
                if not isinstance(exc, NeedDisc):
                    exc.args = (str(exc) + '\n\nThe log: ' + str(log_path),)
                raise
            (dest / 'music').mkdir(exist_ok=True)
            readme = dest / 'music' / 'README.md'
            if not readme.exists():
                readme.write_text(MUSIC_README, encoding='utf-8')
            for src in sorted((Path(__file__).resolve().parent / 'borders').glob('*')):   # beside-the-game pictures
                (dest / 'borders').mkdir(exist_ok=True)
                if not (dest / 'borders' / src.name).exists():
                    shutil.copyfile(src, dest / 'borders' / src.name)
            program = None
            if not LAUNCHER:
                report(game_hi + 1, 'Copying the program...')
                program = self.place_program(dest)
            if menu and program:
                report(game_hi + 3, 'Adding it to the application menu...')
                try:
                    make_menu_entries(program)
                except OSError as exc:
                    warnings.append('The application menu entries could not be made: ' + str(exc))
            if steam and program:
                report(game_hi + 4, 'Adding ' + GAME + ' to Steam...')
                try:
                    count, note = add_to_steam(program, dest, lambda text: report(None, text))
                    self.log('added to Steam for %d account(s)' % count)
                    if note:
                        warnings.append(note)
                except (OSError, ValueError, IndexError, struct.error) as exc:
                    warnings.append(GAME + ' could not be added to Steam: ' + str(exc))
            if textures:
                try:
                    warnings += self.install_textures(dest, report, game_hi + 5, 99, keep_downloads)
                    self.log('hi-res texture pack revision %s installed' % TEXTURES['version'])
                except InterruptedError:
                    self.log('textures: stopped')
                    warnings.append('The hi-res texture pack was not installed: Setup was stopped. Run Setup again '
                                    'to go on (a download goes on where it stopped).')
                except (OSError, ValueError) as exc:
                    self.log('textures: ' + str(exc))
                    warnings.append('The hi-res texture pack could not be installed: ' + str(exc) + ' The game '
                                    'works without it; run Setup again to try again (a download goes on where it '
                                    'stopped).')
            report(100, GAME + ' is ready.')
            for w in warnings:
                self.log('warning: ' + w)
            return warnings
        except (OSError, ValueError, InterruptedError) as exc:
            self.log('stopped: ' + str(exc))
            raise
        finally:
            if self.log_file:
                self.log_file.close()
                self.log_file = None

    @staticmethod
    def place_program(dest):
        """The AppImage that runs the installed game: this one when it is already in the folder, else a copy."""
        image = running_image()
        if not image:
            folder = unpacked_folder()
            return folder / 'AppRun' if folder and folder == dest else None
        if image.parent == dest:
            return image
        target = dest / IMAGE_NAME
        tmp = dest / (IMAGE_NAME + '.part')
        shutil.copyfile(image, tmp)
        tmp.chmod(0o755)
        tmp.replace(target)
        return target


def data_home():
    return Path(os.environ.get('XDG_DATA_HOME') or Path.home() / '.local/share')


def make_menu_entries(program):
    """Auto Modellista, its Config and Insignia Setup in the application menu (each runs the installed AppImage)."""
    apps, icons = data_home() / 'applications', data_home() / 'icons/hicolor/256x256/apps'
    apps.mkdir(parents=True, exist_ok=True)
    icons.mkdir(parents=True, exist_ok=True)
    # Icon= is the icon file's own path, not the theme name: Plasma 5 (SteamOS's Desktop Mode) shows a blank page for
    # a theme name its icon cache doesn't know yet, until the next login
    icon = KEY
    if ICON.is_file():
        (icons / (KEY + '.png')).write_bytes(icon_256())
        icon = str(icons / (KEY + '.png'))
        try:
            os.utime(icons.parents[1])      # the theme folder's time: menus look for new icons
        except OSError:
            pass
    exe = str(program)
    for ch in ('\\', '"', '`', '$'):            # a quoted Exec argument (freedesktop desktop entry rules)
        exe = exe.replace(ch, '\\' + ch)
    exe = exe.replace('%', '%%')
    for name, title, comment, args in (
            (KEY, GAME, 'Auto Modellista (Xbox), recompiled for Linux', ''),
            (KEY + '-config', GAME + ' Config', 'Video, sound and control settings for Auto Modellista', ' --config'),
            (KEY + '-insignia', GAME + ' Insignia Setup', 'Online play for Auto Modellista through Insignia',
             ' --insignia')):
        tmp = apps / (name + '.desktop.tmp')
        tmp.write_text('[Desktop Entry]\nType=Application\nName=%s\nComment=%s\nExec="%s"%s\nIcon=%s\nTerminal=false\n'
                       'Categories=Game;\n' % (title, comment, exe, args, icon), encoding='utf-8')
        tmp.replace(apps / (name + '.desktop'))
    if (icons.parents[1] / 'icon-theme.cache').exists() and shutil.which('gtk-update-icon-cache'):
        subprocess.run(['gtk-update-icon-cache', '-f', '-t', str(icons.parents[1])], env=host_env(),
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    if shutil.which('update-desktop-database'):
        subprocess.run(['update-desktop-database', str(apps)], env=host_env(),
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


# ---------------------------------------------------------------------------------------------------------------
# Steam: Auto Modellista as a non-Steam game in each Steam account's library (userdata/<user>/config/shortcuts.vdf,
# binary VDF) with its icon and library pictures (grid/<id>p.png etc.). Steam reads that file at its start and writes
# it back at its exit, so Setup closes Steam first and starts it again afterwards (not in the Steam Deck's Game Mode,
# where Steam is the session).
# ---------------------------------------------------------------------------------------------------------------
def is_steam_deck():
    try:
        if re.search(r'^ID=["\']?steamos', Path('/etc/os-release').read_text(errors='ignore'), re.M):
            return True
    except OSError:
        pass
    try:
        return Path('/sys/devices/virtual/dmi/id/board_vendor').read_text().strip() == 'Valve'
    except OSError:
        return False


def steam_users():
    """Each Steam account's folder (userdata/<id>) of each Steam install: native, the ~/.steam links, Flatpak."""
    home, seen, users = Path.home(), set(), []
    for root in (home / '.local/share/Steam', home / '.steam/steam', home / '.steam/root',
                 home / '.var/app/com.valvesoftware.Steam/.local/share/Steam'):
        try:
            real = root.resolve()
            if real in seen or not (root / 'userdata').is_dir():
                continue
            seen.add(real)
            users += [u for u in sorted((root / 'userdata').iterdir())
                      if u.name.isdigit() and u.name != '0' and (u / 'config').is_dir()]
        except OSError:
            continue
    return users


def steam_running():
    return subprocess.run(['pgrep', '-x', 'steam'], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                          env=host_env()).returncode == 0 if shutil.which('pgrep') else False


def game_mode():
    """Running inside the Steam Deck's Game Mode (gamescope): Steam is the session there and cannot be restarted."""
    return 'gamescope' in os.environ.get('XDG_CURRENT_DESKTOP', '').lower() or \
        bool(os.environ.get('GAMESCOPE_WAYLAND_DISPLAY'))


def _vdf_read(buf, pos):
    items = []
    while True:
        t = buf[pos]
        pos += 1
        if t == 8:
            return items, pos
        end = buf.index(b'\0', pos)
        key = buf[pos:end].decode('utf-8', 'replace')
        pos = end + 1
        if t == 0:
            val, pos = _vdf_read(buf, pos)
        elif t == 1:
            end = buf.index(b'\0', pos)
            val = buf[pos:end].decode('utf-8', 'replace')
            pos = end + 1
        elif t in (2, 3):
            val = struct.unpack_from('<i' if t == 2 else '<f', buf, pos)[0]
            pos += 4
        elif t == 7:
            val = struct.unpack_from('<Q', buf, pos)[0]
            pos += 8
        else:
            raise ValueError('unknown VDF field type %d' % t)
        items.append([t, key, val])


def _vdf_write(items):
    out = bytearray()
    for t, key, val in items:
        out.append(t)
        out += key.encode('utf-8') + b'\0'
        if t == 0:
            out += _vdf_write(val)
        elif t == 1:
            out += val.encode('utf-8') + b'\0'
        elif t == 2:
            out += struct.pack('<i', val)
        elif t == 3:
            out += struct.pack('<f', val)
        elif t == 7:
            out += struct.pack('<Q', val)
    out.append(8)
    return bytes(out)


def add_to_steam(program, dest, report=lambda text: None):
    """Auto Modellista in each Steam account's library (non-Steam game) with its icon and pictures. Returns the
    number of accounts, and a note when Steam has to be restarted by the player."""
    users = steam_users()
    if not users:
        return 0, ''
    exe, name = '"%s"' % program, GAME
    uid = (zlib.crc32((exe + name).encode('utf-8')) & 0xffffffff) | 0x80000000
    was_running, note = steam_running(), ''
    if was_running and not game_mode():
        report('Closing Steam to add ' + GAME + ' to its library...')
        subprocess.run(['steam', '-shutdown'], env=host_env(), stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        for _ in range(60):
            if not steam_running():
                break
            time.sleep(0.5)
    if steam_running():
        note = 'Restart Steam (or the Steam Deck) to see ' + GAME + ' in the library.'
    for user in users:
        cfg = user / 'config'
        f = cfg / 'shortcuts.vdf'
        top = [[0, 'shortcuts', []]]
        if f.is_file() and f.stat().st_size:
            top = _vdf_read(f.read_bytes(), 0)[0]
            backup = f.with_name('shortcuts.vdf.automodellista-backup')
            if not backup.exists():
                shutil.copyfile(f, backup)
        shortcuts = next((it for it in top if it[0] == 0 and it[1].lower() == 'shortcuts'), None)
        if shortcuts is None:
            shortcuts = [0, 'shortcuts', []]
            top.append(shortcuts)

        def ours(entry):
            fields = {k.lower(): v for t, k, v in entry[2]} if entry[0] == 0 else {}
            e = str(fields.get('exe', ''))
            return e == exe or (fields.get('appname') == name and 'AutoModellista-Recomp' in e)
        grid = cfg / 'grid'
        grid.mkdir(parents=True, exist_ok=True)
        icon = grid / ('%d_icon.png' % uid)
        if ICON.is_file():
            icon.write_bytes(icon_256())
        for art, suffix in (('portrait', 'p'), ('wide', ''), ('hero', '_hero'), ('logo', '_logo')):
            if (STEAM_ART / (art + '.png')).is_file():
                shutil.copyfile(STEAM_ART / (art + '.png'), grid / ('%d%s.png' % (uid, suffix)))
        entry = [[2, 'appid', uid - (1 << 32)], [1, 'AppName', name], [1, 'Exe', exe],
                 [1, 'StartDir', '"%s/"' % dest], [1, 'icon', str(icon) if icon.is_file() else ''],
                 [1, 'ShortcutPath', ''], [1, 'LaunchOptions', ''], [2, 'IsHidden', 0],
                 [2, 'AllowDesktopConfig', 1], [2, 'AllowOverlay', 1], [2, 'OpenVR', 0], [2, 'Devkit', 0],
                 [1, 'DevkitGameID', ''], [2, 'DevkitOverrideAppID', 0], [2, 'LastPlayTime', 0],
                 [1, 'FlatpakAppID', ''], [0, 'tags', []]]
        kept = [e for e in shortcuts[2] if not ours(e)] + [[0, '', entry]]
        shortcuts[2] = [[0, str(i), e[2]] for i, e in enumerate(kept)]
        tmp = f.with_name('shortcuts.vdf.tmp')
        tmp.write_bytes(_vdf_write(top))
        tmp.replace(f)
    if was_running and not game_mode() and not steam_running() and shutil.which('steam'):
        report('Starting Steam again...')
        subprocess.Popen(['steam'], env=host_env(), start_new_session=True, stdout=subprocess.DEVNULL,
                         stderr=subprocess.DEVNULL)
    return len(users), note


def start_installed(dest, config=False):
    """Starts the installed game (or its Config) through the AppImage in dest; run unpacked (testing): the
    programs in this AppDir with AM_ROOT=dest."""
    dest = Path(dest)
    program = dest / IMAGE_NAME
    image = running_image()
    if image and image.parent == dest:
        program = image
    env = host_env()
    for key in ('APPIMAGE', 'APPDIR', 'ARGV0', 'OWD', 'AM_GAME_ISO'):
        env.pop(key, None)
    if program.is_file():
        argv = [str(program)] + (['--config'] if config else [])
    else:
        argv = [str(BIN / ('automodellista_config' if config else 'automodellista_recomp'))]
        env['AM_ROOT'] = str(dest)
        lib = APPDIR / 'usr' / 'lib'
        env['LD_LIBRARY_PATH'] = str(lib) + (':' + env['LD_LIBRARY_PATH'] if env.get('LD_LIBRARY_PATH') else '')
    subprocess.Popen(argv, env=env, cwd=str(dest), start_new_session=True, stdin=subprocess.DEVNULL,
                     stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


# ---------------------------------------------------------------------------------------------------------------
# Headless
# ---------------------------------------------------------------------------------------------------------------
def _absolute(path):
    p = Path(path).expanduser()
    return p.resolve() if p.is_absolute() else (Path(os.environ.get('OWD') or os.getcwd()) / p).resolve()


def headless(args):
    dest = _absolute(args.install)
    last = [-1]

    def report(pct, text):
        if pct is None:
            print('[SETUP] ' + text.splitlines()[0], flush=True)
        elif int(pct) // 5 != last[0] // 5 or pct >= 100:
            last[0] = int(pct)
            print('[SETUP] %3d%% %s' % (pct, text.splitlines()[0]), flush=True)
    try:
        check_destination(dest)
        disc = find_disc(dest)
        if installed_game(dest):
            print('[SETUP] the game files are installed in %s: checking them' % (dest / 'game'), flush=True)
            if disc and not identify(disc):
                disc = None
        elif not disc:
            raise ValueError('No ' + GAME + ' disc found. Name it with --iso <disc image or folder>, or put it beside '
                             'the AppImage.')
        else:
            check_disc(disc)
        if disc:
            print('[SETUP] the disc: %s' % disc, flush=True)
        # a Steam Deck (over SSH, say): the menu entries for Desktop Mode, and Steam's library for Game Mode, but
        # only while Steam is closed (Setup never closes it without asking)
        deck = is_steam_deck()
        menu = not args.no_menu and (deck or bool(os.environ.get('DISPLAY') or os.environ.get('WAYLAND_DISPLAY')))
        to_steam = deck and not args.no_menu and not LAUNCHER and bool(steam_users()) and not steam_running()
        if deck and not to_steam and not args.no_menu and steam_users():
            print('[SETUP] Steam is running: start the AppImage with --setup in Desktop Mode to add ' + GAME +
                  ' to Steam', flush=True)
        if args.textures and not TEXTURES:
            print('[SETUP] this AppImage holds no texture pack pins: the hi-res texture pack is skipped', flush=True)
        for w in Installer().install(dest, disc, menu, report, steam=to_steam, textures=args.textures,
                                     keep_downloads=args.keep_downloads):
            print('[SETUP] ' + w, flush=True)
        image = running_image()
        if not LAUNCHER:
            print('[SETUP] done. To play, start %s' % (image if image and image.parent == dest else
                                                       dest / IMAGE_NAME), flush=True)
        return 0
    except (OSError, ValueError, InterruptedError) as exc:
        print('[SETUP] ' + str(exc), file=sys.stderr, flush=True)
        return 1


# ---------------------------------------------------------------------------------------------------------------
# The window
# ---------------------------------------------------------------------------------------------------------------
LIGHT = dict(BG='#f6f4fb', BAR='#e5dff2', FIELD='#ffffff', LINE='#9a85c9', FG='#1f1540', MUTED='#6c6585',
             BUTTON='#6242a0', BUTTON_HOT='#7a5cbc', TITLE_FILL='#6242a0', TITLE_EDGE='#9a7fd6', TITLE_FG='#ffffff')
DARK = dict(BG='#17112b', BAR='#0e0a1d', FIELD='#231a40', LINE='#7a5cbc', FG='#ece8f7', MUTED='#a59dc2',
            BUTTON='#4a3180', BUTTON_HOT='#5d3fa0', TITLE_FILL='#4a3180', TITLE_EDGE='#9a7fd6', TITLE_FG='#ffffff')
ACCENT, ACCENT_HOT, ACCENT_EDGE, ON_ACCENT = '#f6b61e', '#ffc94a', '#ffd978', '#1a1300'
SIDE_BG = '#6242a0'                     # the icon's own purple, around it


def _ask(args):
    try:
        return subprocess.run(args, capture_output=True, text=True, timeout=1.5, env=host_env()).stdout
    except (OSError, subprocess.SubprocessError):
        return ''


def system_dark():
    """True when the desktop is in dark mode (the freedesktop portal, GNOME, KDE, GTK_THEME); light when nothing
    says so. AM_UI_THEME=light or dark overrides it."""
    force = os.environ.get('AM_UI_THEME', '').lower()
    if force in ('light', 'dark'):
        return force == 'dark'
    for method in ('ReadOne', 'Read'):
        out = _ask(['gdbus', 'call', '--session', '--dest', 'org.freedesktop.portal.Desktop',
                    '--object-path', '/org/freedesktop/portal/desktop',
                    '--method', 'org.freedesktop.portal.Settings.' + method,
                    'org.freedesktop.appearance', 'color-scheme'])
        m = re.search(r'uint32 (\d)', out)
        if m and m.group(1) in '12':
            return m.group(1) == '1'
    out = _ask(['gsettings', 'get', 'org.gnome.desktop.interface', 'color-scheme'])
    if 'prefer-dark' in out:
        return True
    if 'prefer-light' in out:
        return False
    if os.environ.get('GTK_THEME', '').lower().endswith(':dark'):
        return True
    kde = Path(os.environ.get('XDG_CONFIG_HOME') or Path.home() / '.config') / 'kdeglobals'
    try:
        cp = configparser.ConfigParser(interpolation=None, strict=False)
        cp.read(kde, encoding='utf-8')
        rgb = [int(v) for v in cp.get('Colors:Window', 'BackgroundNormal').split(',')[:3]]
        return sum(rgb) < 3 * 110
    except (configparser.Error, OSError, ValueError):
        pass
    return 'dark' in _ask(['gsettings', 'get', 'org.gnome.desktop.interface', 'gtk-theme']).lower()


def pick(root, title, folder, start, filedialog):
    """A file or folder picker: the desktop's own (kdialog on KDE, zenity) when there is one, else Tk's."""
    start = str(start or Path.home())
    kde = 'kde' in os.environ.get('XDG_CURRENT_DESKTOP', '').lower()
    zenity = ['zenity', '--file-selection', '--title=' + title, '--filename=' + start.rstrip('/') + '/']
    zenity += ['--directory'] if folder else ['--file-filter=Disc images | *.iso *.ISO *.xiso *.XISO',
                                              '--file-filter=All files | *']
    kdialog = ['kdialog', '--title', title] + (['--getexistingdirectory', start] if folder else
                                               ['--getopenfilename', start,
                                                'Disc images (*.iso *.ISO *.xiso *.XISO)'])
    tools = [kdialog, zenity] if kde else [zenity, kdialog]
    args = next((t for t in tools if shutil.which(t[0])), None)
    if args:
        try:
            r = subprocess.run(args, capture_output=True, text=True, env=host_env())
            if r.returncode in (0, 1):
                return r.stdout.strip()
        except OSError:
            pass
    if folder:
        return filedialog.askdirectory(parent=root, title=title, initialdir=start) or ''
    return filedialog.askopenfilename(parent=root, title=title, initialdir=start,
                                      filetypes=[('Disc images', '*.iso *.xiso *.ISO *.XISO'), ('All files', '*')]) or ''


def display_answers():
    """True when the X display in DISPLAY answers (Tk needs X; Wayland desktops have XWayland). Checked with a short
    timeout first: Xlib waits a long time for a display that is not there (a stale DISPLAY over SSH), and then
    Setup would hang instead of installing headless."""
    import socket
    m = re.match(r'^(?:unix)?([^:]*):(\d+)', os.environ.get('DISPLAY', ''))
    if not m:
        return False
    host, num = m.group(1), int(m.group(2))
    targets = []
    if host in ('', 'unix'):
        targets += [(socket.AF_UNIX, '\0/tmp/.X11-unix/X%d' % num), (socket.AF_UNIX, '/tmp/.X11-unix/X%d' % num)]
    if host not in ('', 'unix') or not targets:
        targets.append((socket.AF_INET, (host or 'localhost', 6000 + num)))
    for family, addr in targets:
        try:
            with socket.socket(family, socket.SOCK_STREAM) as so:
                so.settimeout(2)
                so.connect(addr)
                return True
        except OSError:
            continue
    return False


def gui(start_folder):
    try:
        import tkinter as tk
        from tkinter import ttk, filedialog, messagebox
    except ImportError as exc:
        print('Setup cannot open a window (%s).' % exc, file=sys.stderr)
        return 2
    try:
        if not display_answers():
            raise tk.TclError('no X display answers at "%s"' % os.environ.get('DISPLAY', ''))
        root = tk.Tk(className=KEY + '-setup')
    except tk.TclError as exc:
        print('Setup cannot open a window (%s). Install from a terminal instead:\n  %s --install <folder> '
              '[--iso <disc image or folder>]' % (exc, os.environ.get('APPIMAGE', IMAGE_NAME)), file=sys.stderr)
        return 2
    c = DARK if system_dark() else LIGHT
    root.title(TITLE + (' ' + VERSION if VERSION else ''))
    root.geometry('900x600')
    root.minsize(900, 600)
    root.configure(bg=c['BG'])
    font = ('DejaVu Sans', 10)
    style = ttk.Style()
    style.theme_use('clam')
    style.configure('.', background=c['BG'], foreground=c['FG'], fieldbackground=c['FIELD'],
                    bordercolor=c['LINE'], lightcolor=c['LINE'], darkcolor=c['LINE'], troughcolor=c['FIELD'],
                    focuscolor=ACCENT, font=font)
    style.configure('TButton', padding=(16, 8), background=c['BUTTON'], foreground='#ffffff',
                    font=('DejaVu Sans', 10, 'bold'))
    style.map('TButton', background=[('disabled', c['BAR']), ('active', c['BUTTON_HOT'])],
              foreground=[('disabled', c['MUTED'])])
    style.configure('Next.TButton', background=ACCENT, foreground=ON_ACCENT, bordercolor=ACCENT_EDGE)
    style.map('Next.TButton', background=[('disabled', c['BAR']), ('active', ACCENT_HOT)],
              foreground=[('disabled', c['MUTED'])])
    style.configure('TCheckbutton', padding=6, background=c['BG'], indicatorbackground=c['FIELD'],
                    indicatorforeground=c['FG'])
    style.map('TCheckbutton', background=[('active', c['BG'])], indicatorbackground=[('selected', ACCENT)])
    style.configure('TEntry', insertcolor=c['FG'], padding=6, foreground=c['FG'])
    style.configure('TProgressbar', background=ACCENT, thickness=18)

    sidebar = tk.Frame(root, bg=SIDE_BG, width=290)
    sidebar.pack(side='left', fill='y')
    sidebar.pack_propagate(False)
    if ICON.is_file():
        try:
            icon = tk.PhotoImage(file=str(ICON))
            root.iconphoto(True, icon.subsample(max(1, icon.width() // 128)))
            side = icon.subsample(max(1, icon.width() // 256))
            tk.Label(sidebar, image=side, bg=SIDE_BG, borderwidth=0).pack(anchor='n', pady=(17, 6))
        except tk.TclError:
            pass
    tk.Label(sidebar, text='AUTO MODELLISTA\nRECOMP', bg=SIDE_BG, fg='#ffffff', justify='center',
             font=('DejaVu Sans', 15, 'bold')).pack(pady=(10, 4))
    tk.Frame(sidebar, bg=ACCENT, height=4, width=120).pack(pady=(4, 8))
    if VERSION:
        tk.Label(sidebar, text='Linux ' + VERSION, bg=SIDE_BG, fg='#e4dcf5', font=('DejaVu Sans', 10)).pack()
    shell = tk.Frame(root, bg=c['BG'])
    shell.pack(fill='both', expand=True)
    header = tk.Canvas(shell, height=84, bg=c['BG'], highlightthickness=0)
    header.pack(fill='x', side='top')
    title = ['']

    def draw_header(event=None):
        # the title frame: a band with two cut corners, a thin outline around it
        header.delete('all')
        w = max(420, header.winfo_width())
        x0, y0, x1, y1, k = 20, 20, w - 20, 70, 14
        outer = [x0 - 5, y0 - 5, x1 + 5, y0 - 5, x1 + 5, y1 + 5 - k, x1 + 5 - k, y1 + 5, x0 - 5, y1 + 5, x0 - 5, y0 - 5 + k]
        header.create_polygon(outer, fill='', outline=c['TITLE_EDGE'], width=1)
        inner = [x0 + k, y0, x1, y0, x1, y1 - k, x1 - k, y1, x0, y1, x0, y0 + k]
        header.create_polygon(inner, fill=c['TITLE_FILL'], outline=c['TITLE_EDGE'], width=2)
        header.create_line(x0 + 22, y1 - 6, x0 + 82, y1 - 6, fill=ACCENT, width=3)
        header.create_text(x0 + 22, (y0 + y1) // 2 - 2, text=title[0], anchor='w', fill=c['TITLE_FG'],
                           font=('DejaVu Sans', 17, 'bold'))
    header.bind('<Configure>', draw_header)
    bar = tk.Frame(shell, bg=c['BAR'], padx=18, pady=12)
    bar.pack(fill='x', side='bottom')
    body = tk.Frame(shell, bg=c['BG'], padx=26, pady=10)
    body.pack(fill='both', expand=True)

    WELCOME, FOLDER, DISC, VERIFY, OPTIONS, READY, INSTALL, DONE = range(8)
    s = dict(step=WELCOME, busy=False, history=[], reuse_game=False, warnings=[], found=None)
    destination = tk.StringVar(value=str(start_folder))
    disc = tk.StringVar()
    menu = tk.BooleanVar(value=True)
    deck = is_steam_deck()
    has_steam = not LAUNCHER and bool(steam_users())
    steam = tk.BooleanVar(value=deck and has_steam)
    hires = tk.BooleanVar(value=False)      # unticked by default: a 700 MB download
    delete_parts = tk.BooleanVar(value=True)
    progress = tk.DoubleVar()
    status = tk.StringVar()
    events = queue.Queue()
    installer = Installer()

    def label(text, size=10, bold=False, muted=False, pad=12):
        if size >= 17:                                   # the page's heading goes in the title frame
            title[0] = text.upper()
            draw_header()
            return None
        w = tk.Label(body, text=text, bg=c['BG'], fg=c['MUTED'] if muted else c['FG'], justify='left', anchor='w',
                     wraplength=540, font=('DejaVu Sans', size, 'bold' if bold else 'normal'))
        w.pack(fill='x', pady=(0, pad))
        return w

    def size_text(n):
        return '%.1f GB' % (n / 1e9)

    def open_folder():
        subprocess.Popen(['xdg-open', destination.get()], env=host_env(), stdout=subprocess.DEVNULL,
                         stderr=subprocess.DEVNULL)

    def launch(config):
        try:
            start_installed(destination.get(), config)
        except OSError as exc:
            messagebox.showerror((GAME + ' Config' if config else GAME) + ' could not be started', str(exc),
                                 parent=root)
            return False
        return True

    def render():
        for child in body.winfo_children():
            child.destroy()
        step = s['step']
        back.configure(state='normal' if s['history'] and step not in (VERIFY, INSTALL, DONE) else 'disabled')
        next_button.configure(text='Next  →', state='normal')
        close_button.configure(text='Stop' if step == INSTALL else 'Close')
        if step == WELCOME and installed_game(start_folder):
            label('Welcome to Auto Modellista Recomp', 20)
            label('Auto Modellista is installed in:\n' + str(start_folder), 13, pad=16)
            label('Setup checks the game files again (and repairs them from your disc when one is missing or '
                  'damaged), can add the hi-res texture pack, and makes the menu entries again. Your saves and '
                  'settings are kept.')
            label('To install into another folder, choose it on the next page.', muted=True)
        elif step == WELCOME:
            label('Welcome to Auto Modellista Recomp', 20)
            label('Capcom\'s Auto Modellista (Xbox), recompiled to run natively on Linux.', 13, pad=16)
            label('Setup copies the game files from your own Auto Modellista disc and checks every one. You need the '
                  'disc (USA, Japan) as a disc image (.iso, .xiso) or a folder with its files. The hi-res texture '
                  'pack is optional.')
            label('Everything (game files, saves, settings, logs) stays in the folder you choose. No administrator '
                  'access is needed.')
            if s['found']:
                label('Found: ' + Path(s['found']).name, muted=True)
        elif step == FOLDER:
            label('Choose the install folder', 20)
            label('Install into an empty folder, the folder this AppImage is in, or an existing Auto Modellista '
                  'Recomp folder (Setup checks the game files already there and keeps your saves). Setup puts a '
                  'copy of the AppImage in it: start that one to play.')
            ttk.Entry(body, textvariable=destination).pack(fill='x', pady=(4, 8))
            row = tk.Frame(body, bg=c['BG'])
            row.pack(fill='x')

            def browse():
                chosen = pick(root, 'Choose the folder for Auto Modellista', True, Path(destination.get()).parent,
                              filedialog)
                if chosen:
                    folder = Path(chosen)
                    if not usable_as_is(folder):
                        folder /= 'Auto Modellista Recomp'
                    destination.set(str(folder))
            ttk.Button(row, text='Browse...', command=browse).pack(side='right')
            image = running_image()
            if image:
                ttk.Button(row, text='Use this AppImage’s folder',
                           command=lambda: destination.set(str(image.parent))).pack(side='right', padx=8)
            try:
                label('Free space there: ' + size_text(free_space(destination.get())) + '   (the game needs ' +
                      size_text(GAME_BYTES) + ')', muted=True, pad=0).pack_configure(pady=(16, 0))
            except (OSError, ValueError):
                pass
        elif step == DISC:
            label('Your copy of the game', 20)
            label('Select your Auto Modellista disc (USA, Japan): a disc image (.iso, .xiso) or a folder with its '
                  'files. Every file is checked as it is copied; the disc image itself is only read.')
            ttk.Entry(body, textvariable=disc).pack(fill='x', pady=(0, 8))
            row = tk.Frame(body, bg=c['BG'])
            row.pack(fill='x', pady=(0, 14))

            def browse_disc(folder):
                start = Path(disc.get()).parent if disc.get() else (disc_folders(destination.get()) or
                                                                     [Path.home()])[0]
                chosen = pick(root, 'Choose the folder with the disc\'s files' if folder else
                              'Choose your Auto Modellista disc image', folder, start, filedialog)
                if chosen:
                    disc.set(chosen)
            ttk.Button(row, text='Disc image...', command=lambda: browse_disc(False)).pack(side='left', padx=(0, 8))
            ttk.Button(row, text='Folder...', command=lambda: browse_disc(True)).pack(side='left')
            if s['found'] and disc.get() == s['found']:
                label('Found beside Setup.', muted=True)
        elif step == VERIFY:
            label('Checking your disc', 20)
            label('Reading the disc\'s file list...')
            pb = ttk.Progressbar(body, mode='indeterminate')
            pb.pack(fill='x', pady=16)
            pb.start(12)
            tk.Label(body, textvariable=status, bg=c['BG'], fg=c['FG'], wraplength=540, anchor='w',
                     justify='left').pack(fill='x')
            next_button.configure(state='disabled')
        elif step == OPTIONS:
            label('Options', 20)
            if s['reuse_game']:
                label('The game files are installed in this folder. Setup checks them again (and repairs them from '
                      'your disc when one is missing or damaged).', muted=True)
            if LAUNCHER:
                label('RecompLauncher keeps the menu entries and shortcuts for this install.', muted=True)
            elif deck:
                label('This is a Steam Deck: Setup can put Auto Modellista in both modes.', pad=6)
            if not LAUNCHER:
                ttk.Checkbutton(body, text='Add Auto Modellista, its Config and Insignia Setup to the application '
                                'menu', variable=menu).pack(anchor='w')
            if LAUNCHER:
                pass
            elif has_steam:
                ttk.Checkbutton(body, text='Add Auto Modellista to Steam' + (' (Game Mode: Library > Non-Steam)'
                                                                              if deck else ' (Library > Non-Steam)'),
                                variable=steam).pack(anchor='w')
                label('Steam closes for a moment and starts again to show it.', muted=True, pad=4)
            else:
                label('For Steam: after Setup, open Steam and choose Add a Game > Add a Non-Steam Game > '
                      'Auto Modellista.', muted=True, pad=4)
            if TEXTURES:
                dest = destination.get()
                if textures_installed(dest):
                    label('The hi-res texture pack (revision %s) is installed.' % TEXTURES['version'],
                          muted=True).pack_configure(pady=(10, 0))
                else:
                    patch = textures_patchable(dest)
                    ttk.Checkbutton(body, variable=hires, command=lambda: parts_box.state(
                        ['!disabled'] if hires.get() else ['disabled']), text=(
                        'Update the hi-res texture pack to revision %s' % TEXTURES['version'] if patch else
                        'Install the hi-res texture pack (revision %s)' % TEXTURES['version'])
                        ).pack(anchor='w', pady=(10, 0))
                    down = textures_download(dest)
                    size = TEXTURES['patch']['unpacked'] if patch else TEXTURES['unpacked']
                    label(('About %d MB to download from GitHub' % (down // 1000000) if down else
                           'The parts are already here (no download)') +
                          (' and %.1f GB on disk.' % (size / 1e9) if size > 1e9 else ' and %d MB on disk.' %
                           (size // 1000000)) + ' Texture parts beside the AppImage are used instead of '
                          'downloading. Config turns hi-res textures on and off.', muted=True, pad=0)
                    parts_box = ttk.Checkbutton(body, variable=delete_parts,
                                                text='Delete the downloaded parts afterwards')
                    parts_box.pack(anchor='w', padx=(24, 0))
                    parts_box.state(['!disabled'] if hires.get() else ['disabled'])
        elif step == READY:
            label('Ready to install', 20)
            label('Folder:\n' + destination.get())
            label('Game files:\n' + (('Check the installed game files' + (' (repair from ' + Path(disc.get()).name +
                                                                          ' if needed)' if disc.get() else ''))
                                     if s['reuse_game'] else disc.get()))
            if not LAUNCHER:
                label('Application menu: ' + ('Yes' if menu.get() else 'No') +
                      ('     Steam: ' + ('Yes' if steam.get() else 'No') if has_steam else ''))
            if TEXTURES and hires.get() and not textures_installed(destination.get()):
                down = textures_download(destination.get())
                label('Hi-res texture pack: ' + ('download %d MB, then unpack' % (down // 1000000) if down else
                                                 'unpack') + (' (the parts are kept)' if not delete_parts.get()
                                                              else ''))
            next_button.configure(text='Install')
        elif step == INSTALL:
            label('Installing', 20)
            label('Game files  →  program and menu entries' + ('  →  hi-res textures' if hires.get() and
                                                               not textures_installed(destination.get()) else ''),
                  muted=True)
            ttk.Progressbar(body, variable=progress, maximum=100).pack(fill='x', pady=16)
            tk.Label(body, textvariable=status, bg=c['BG'], fg=c['FG'], wraplength=540, anchor='w',
                     justify='left').pack(fill='x')
            label('This takes a few minutes.', muted=True).pack_configure(pady=(12, 0))
            next_button.configure(state='disabled')
        else:
            label('Auto Modellista is ready', 20)
            label('Auto Modellista Recomp is installed in:\n' + destination.get())
            if not LAUNCHER:
                label('To play, start ' + IMAGE_NAME + ' in that folder' +
                      (', or Auto Modellista in the application menu.' if menu.get() else '.'))
            if has_steam and steam.get() and not LAUNCHER:
                label('In Steam' + (' and the Steam Deck\'s Game Mode' if deck else '') +
                      ': Library > Non-Steam > Auto Modellista.')
            for w in s['warnings']:
                label(w, muted=True)
            label('Config sets the video, sound and controls. Your own music goes in the music folder (its '
                  'README says how).', muted=True)
            row = tk.Frame(body, bg=c['BG'])
            row.pack(fill='x', pady=(4, 0))
            ttk.Button(row, text='Open Config', command=lambda: launch(True)).pack(side='left', padx=(0, 8))
            ttk.Button(row, text='Open the install folder', command=open_folder).pack(side='left')
            next_button.configure(text='Play now')

    def go(step):
        if s['step'] != VERIFY:
            s['history'].append(s['step'])
        s['step'] = step
        render()

    def verify_worker(g):
        try:
            events.put(('status', 'Reading ' + Path(g).name + '...'))
            kind = check_disc(g)
            events.put(('status', 'This is the supported Auto Modellista disc (' + kind + ').'))
            events.put(('verified',))
        except (OSError, ValueError) as exc:
            events.put(('verify-error', str(exc)))

    def install_worker(dest, g, m, st, tex, keep):
        try:
            warnings = installer.install(dest, g, m, lambda pct, text: events.put(('progress', pct, text)),
                                         steam=st, textures=tex, keep_downloads=keep)
            events.put(('done', warnings))
        except NeedDisc as exc:
            events.put(('need-disc', str(exc)))
        except (OSError, ValueError, InterruptedError) as exc:
            events.put(('error', str(exc)))

    def advance():
        step = s['step']
        if step == DONE:
            if launch(False):
                root.destroy()
            return
        if step == WELCOME:
            go(FOLDER)
        elif step == FOLDER:
            p = Path(destination.get().strip()).expanduser()
            try:
                check_destination(p)
                p = p.resolve()
            except (OSError, ValueError) as exc:
                messagebox.showerror('Install folder', str(exc), parent=root)
                return
            destination.set(str(p))
            s['reuse_game'] = installed_game(p)
            if not s['found']:                  # the install folder is a place to look too
                s['found'] = find_disc(p)
            if not disc.get() and s['found']:
                disc.set(s['found'])
            go(OPTIONS if s['reuse_game'] else DISC)
        elif step == DISC:
            if not disc.get().strip():
                messagebox.showerror('Your disc', 'Select your Auto Modellista disc image or the folder with its '
                                     'files.', parent=root)
                return
            s['history'].append(s['step'])
            s['step'] = VERIFY
            s['busy'] = True
            status.set('')
            render()
            threading.Thread(target=verify_worker, args=(disc.get().strip(),), daemon=True).start()
        elif step == OPTIONS:
            go(READY)
        elif step == READY:
            g = disc.get().strip() or None
            if s['reuse_game'] and g and not identify(g):
                g = None                        # a repair only uses a disc that is the right one
            go(INSTALL)
            progress.set(0)
            status.set('')
            s['busy'] = True
            installer.stopped = False
            threading.Thread(target=install_worker, daemon=True, args=(
                destination.get(), g, menu.get(), has_steam and steam.get(), hires.get(),
                not delete_parts.get())).start()

    def previous():
        if s['history']:
            s['step'] = s['history'].pop()
            render()

    def poll():
        try:
            while True:
                ev = events.get_nowait()
                if ev[0] == 'status':
                    status.set(ev[1])
                elif ev[0] == 'progress':
                    if ev[1] is None:
                        status.set(ev[2])
                    else:
                        progress.set(ev[1])
                        status.set('%d%%  %s' % (ev[1], ev[2]))
                elif ev[0] == 'verified':
                    s['busy'] = False
                    s['step'] = OPTIONS
                    render()
                elif ev[0] == 'verify-error':
                    s['busy'] = False
                    s['step'] = DISC
                    while s['history'] and s['history'][-1] >= DISC:
                        s['history'].pop()
                    render()
                    messagebox.showerror('The disc could not be used', ev[1], parent=root)
                elif ev[0] == 'found':
                    s['found'] = ev[1]
                    if s['step'] == WELCOME:
                        render()
                elif ev[0] == 'done':
                    s['busy'] = False
                    s['warnings'] = ev[1]
                    s['history'] = []
                    s['step'] = DONE
                    render()
                elif ev[0] == 'need-disc':
                    s['busy'] = False
                    s['reuse_game'] = False
                    s['step'] = DISC
                    s['history'] = [WELCOME, FOLDER]
                    render()
                    messagebox.showerror('Your disc is needed', ev[1], parent=root)
                elif ev[0] == 'error':
                    s['busy'] = False
                    s['step'] = READY
                    if s['history'] and s['history'][-1] == READY:
                        s['history'].pop()
                    render()
                    messagebox.showerror('Setup stopped', ev[1], parent=root)
        except queue.Empty:
            pass
        root.after(100, poll)

    def close():
        if s['busy']:
            if s['step'] == INSTALL and messagebox.askyesno(
                    'Stop Setup?', 'Stop Setup? You can run it again later (a download goes on where it stopped).',
                    parent=root):
                installer.stop()
            return
        root.destroy()

    def scan():
        events.put(('found', find_disc(start_folder)))

    close_button = ttk.Button(bar, text='Close', command=close)
    close_button.pack(side='left')
    next_button = ttk.Button(bar, text='Next', command=advance, style='Next.TButton')
    next_button.pack(side='right')
    back = ttk.Button(bar, text='←  Back', command=previous)
    back.pack(side='right', padx=8)
    bar.lift()                  # the page's own fields come first when Tab moves the focus
    root.protocol('WM_DELETE_WINDOW', close)
    root.bind('<Return>', lambda e: next_button.instate(['!disabled']) and advance())
    render()
    threading.Thread(target=scan, daemon=True).start()
    root.after(300, lambda: (root.lift(), root.focus_force()))
    poll()
    root.mainloop()
    installer.stop()            # the window closed while a helper ran (it never should): leave none behind
    return 0


def default_folder():
    """The AppImage's own folder when the game is installed there, else ~/Games/Auto Modellista Recomp."""
    image = running_image()
    if image and installed_game(image.parent):
        return image.parent
    return unpacked_folder() or DEFAULT_FOLDER


def get_textures(folder, check):
    """Config's TEXTURES page (src/am_texjob.c, through AppRun --get-textures): the pack's state, or its install, as
    the lines Config reads: "state none|older|current <bytes to download> <revision>", "progress <0..1000 or -1>
    <text>", "error <why>", "stopped", "done". SIGTERM (Config's stop button) stops it; what was downloaded is kept."""
    import signal
    dest = _absolute(folder)

    def state():
        if not TEXTURES:
            print('state none 0 ?', flush=True)
            return
        what = 'current' if textures_installed(dest) else 'older' if textures_patchable(dest) else 'none'
        print('state %s %d %s' % (what, textures_download(dest), TEXTURES['version']), flush=True)
    if check:
        state()
        return 0
    if not TEXTURES:
        print('error This AppImage holds no texture pack pins.', flush=True)
        return 1
    inst = Installer()

    def on_term(*_):
        inst.stop()
        raise InterruptedError('stopped')
    signal.signal(signal.SIGTERM, on_term)

    def report(pct, text):
        line = text.splitlines()[0] if text else ''
        print('progress %d %s' % (-1 if pct is None else int(pct * 10), line), flush=True)
    try:
        if not installed_game(dest) and not (dest / 'automodellista.ini').is_file():
            raise ValueError('%s is not an Auto Modellista folder.' % dest)
        if not textures_installed(dest):
            inst.install_textures(dest, report, 0, 100)
    except InterruptedError:
        print('stopped', flush=True)
        return 2
    except Exception as e:                      # the reason, for the page
        print('error %s' % (str(e).splitlines()[0] if str(e) else type(e).__name__), flush=True)
        return 1
    state()
    print('done', flush=True)
    return 0


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--install', metavar='FOLDER', help='install without a window (headless)')
    parser.add_argument('--iso', help='the Auto Modellista disc image or folder')
    parser.add_argument('--no-menu', action='store_true', help='do not add Auto Modellista to the application menu')
    parser.add_argument('--textures', action='store_true', help='also install the hi-res texture pack (about '
                        '%d MB download)' % ((TEXTURES or {}).get('download', 0) // 1000000))
    parser.add_argument('--keep-downloads', action='store_true', help='keep the downloaded texture pack parts')
    parser.add_argument('--get-textures', metavar='FOLDER', help=argparse.SUPPRESS)    # Config's TEXTURES page
    parser.add_argument('--check', action='store_true', help=argparse.SUPPRESS)
    args, _ = parser.parse_known_args()
    if args.iso:
        os.environ['AM_GAME_ISO'] = str(_absolute(args.iso))
    if args.get_textures:
        return get_textures(args.get_textures, args.check)
    if args.install:
        return headless(args)
    return gui(default_folder())


if __name__ == '__main__':
    sys.exit(main())
