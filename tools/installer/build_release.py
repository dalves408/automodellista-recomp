"""Builds the Auto Modellista Recomp player release (after Halo 2 Recomp's build_installer.py and
recomplauncher_manifest.py).

    python tools/installer/build_release.py --version 1.0.0 [--skip-build] [--iscc <ISCC.exe>]

Output in tools/installer/Output (git-ignored), each with a .sha256:
    AutoModellista-Recomp-Setup-<version>.exe              the game's Setup (asks for the player's disc)
    AutoModellista-Recomp-v<version>-Windows-x64.zip       the RecompLauncher release (recomplauncher.json on top)
    AutoModellista-Recomp-HiRes-Textures-<n>-Setup.exe     the texture add-on, when texture_payload.iss exists
The programs hold code translated from the game, so none of these is committed. The programs' .pdb files are kept in
out/symbols/<version> and never shipped.

Needs: Visual Studio 2022 C++ build tools, CMake, Inno Setup 6, Python with Pillow, and the generated code
(src/recomp/gen: the recomp pipeline, from your own default.xbe; README, Building).
"""
import argparse
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import zipfile
from pathlib import Path

try:
    from PIL import Image, ImageDraw, ImageFont
except ImportError:     # only Setup's pictures need Pillow: --json-only runs without it (the Linux AppImage build)
    Image = ImageDraw = ImageFont = None

ROOT = Path(__file__).resolve().parents[2]
BUILD = ROOT / 'build' / 'Release'
INSTALLER = ROOT / 'tools' / 'installer'
OUTPUT = INSTALLER / 'Output'
BORDERS = ROOT / 'tools' / 'borders'
REPO = 'dalves408/automodellista-recomp'
# The Linux release (scripts/linux/appimage/build_appimage.sh): the AppImage, and a tarball of the same folder. The
# launcher unpacks the AppImage into the game's folder and starts its AppRun (an .AppImage entry is rebound to the
# downloaded file's real name); installed from the tarball, the same AppRun is at the top of the folder.
LINUX_APPIMAGE = 'AutoModellista-Recomp-x86_64.AppImage'
SMALL_SIZES = (55, 64, 80, 96, 128)
TARGETS = ('automodellista_recomp', 'am_config', 'setup_insignia', 'am_import', 'am_texture_download')
# The release ZIP: name in the ZIP <- name in build/Release
PROGRAMS = {
    'automodellista_recomp.exe': 'automodellista_recomp.exe',
    'Config.exe': 'Config.exe',
    'Setup Insignia.exe': 'Setup Insignia.exe',
    'am_import.exe': 'am_import.exe',
    'am_texture_download.exe': 'am_texture_download.exe',   # Config's TEXTURES page runs it (--install)
    'SDL3.dll': 'SDL3.dll',
}

# The game's menus (src/am_ui.c)
PURPLE, PURPLE_DK, PURPLE_LT = (98, 66, 160), (58, 38, 112), (112, 82, 172)
PANEL, SCAN, NAVY, BLUE, GOLD = (238, 239, 245), (226, 228, 238), (12, 18, 70), (36, 88, 166), (246, 182, 30)
INDIGO, WHITE, BLACK, SHADOW = (58, 44, 140), (255, 255, 255), (0, 0, 0), (64, 70, 118)


def find_iscc():
    places = [os.environ.get('ISCC_EXE', '')]
    if os.environ.get('LOCALAPPDATA'):
        places.append(str(Path(os.environ['LOCALAPPDATA']) / 'Programs' / 'Inno Setup 6' / 'ISCC.exe'))
    for env in ('ProgramFiles(x86)', 'ProgramFiles'):
        if os.environ.get(env):
            places.append(str(Path(os.environ[env]) / 'Inno Setup 6' / 'ISCC.exe'))
    places.append(shutil.which('ISCC') or '')
    for place in places:
        if place and Path(place).is_file():
            return Path(place)
    sys.exit('Inno Setup 6 (ISCC.exe) was not found: install it, or pass --iscc <path> (or set ISCC_EXE).')


def run(*command):
    print('>', ' '.join(str(c) for c in command), flush=True)
    subprocess.run([str(c) for c in command], check=True, cwd=ROOT)


def check_version(version):
    """src/am_version.h is the one place the version lives; it must match the release being built."""
    if not re.fullmatch(r'\d+\.\d+\.\d+', version):
        sys.exit('version must look like 1.0.0')
    text = (ROOT / 'src' / 'am_version.h').read_text(encoding='utf-8')
    have = re.search(r'#define AM_VERSION_STR\s+"([^"]+)"', text).group(1)
    if have != version:
        sys.exit(f'src/am_version.h says {have}: set AM_VERSION_MAJOR/MINOR/PATCH and AM_VERSION_STR to {version}')


# ---- the wizard's pictures, in the menus' look ---------------------------------------------------------------------
def font(name, size):
    return ImageFont.truetype(str(Path(os.environ.get('WINDIR', 'C:/Windows')) / 'Fonts' / name), size)


def tag(d, box, text, size):
    """The menus' title tag: navy-blue with a gold rim, white lettering with the navy drop shadow."""
    x0, y0, x1, y1 = box
    r = (y1 - y0) // 2
    d.rounded_rectangle((x0 - 4, y0 - 4, x1 + 4, y1 + 4), r + 4, fill=BLACK)
    d.rounded_rectangle(box, r, fill=GOLD)
    d.rounded_rectangle((x0 + 8, y0 + 8, x1 - 8, y1 - 8), r - 8, fill=BLUE)
    f = font('seguibl.ttf', size)
    cx, cy = (x0 + x1) / 2, (y0 + y1) / 2 - 2
    d.text((cx + 3, cy + 4), text, font=f, fill=SHADOW, anchor='mm')
    d.text((cx, cy), text, font=f, fill=WHITE, anchor='mm')


def checker(d, x0, y0, x1, sq):
    for i, x in enumerate(range(x0, x1, sq)):
        d.rectangle((x, y0, x + sq, y0 + sq), fill=BLACK if i % 2 else WHITE)
        d.rectangle((x, y0 + sq, x + sq, y0 + 2 * sq), fill=WHITE if i % 2 else BLACK)


def wizard_images():
    icon = Image.open(ROOT / 'assets' / 'icon-1024.png').convert('RGBA')

    # behind every page: the white screen with its scan lines, the purple frame round it, a checkered strip
    w, h = 1491, 1080
    back = Image.new('RGB', (w, h), PANEL)
    d = ImageDraw.Draw(back)
    for y in range(0, h, 12):
        d.rectangle((0, y, w, y + 4), fill=SCAN)
    d.rectangle((0, 0, w, 18), fill=PURPLE)
    d.rectangle((0, h - 40, w, h), fill=PURPLE)
    checker(d, 0, h - 40, w, 20)
    back.save(INSTALLER / 'wizard_back.png')

    # the Welcome and Finished pages' side picture (164:314): the options screens' purple frame with its stripes,
    # the icon on the white screen, the title tag, the checkered flag strip
    w, h = 410, 785
    side = Image.new('RGB', (w, h), PURPLE)
    d = ImageDraw.Draw(side)
    for x in range(0, 120, 18):
        d.rectangle((x, 0, x + 8, h), fill=PURPLE_LT)
    d.rounded_rectangle((26, 120, w - 26, h - 120), 60, fill=PURPLE_DK)
    d.rounded_rectangle((36, 130, w - 36, h - 130), 52, fill=PANEL)
    for y in range(140, h - 140, 10):
        d.rectangle((40, y, w - 40, y + 3), fill=SCAN)
    tag(d, (40, 30, w - 40, 104), 'auto modellista', 40)
    size = 250
    small = icon.resize((size, size), Image.LANCZOS)
    side.paste(small, ((w - size) // 2, 170), small)
    d.text((w / 2, 470), 'RECOMP', font=font('seguibl.ttf', 44), fill=INDIGO, anchor='mm')
    d.line([(80, 505), (w - 80, 505)], fill=INDIGO, width=2)
    for i, line in enumerate(('Original Xbox Auto Modellista,', 'recompiled to run natively', 'on Windows')):
        d.text((w / 2, 540 + i * 32), line, font=font('segoeuib.ttf', 21), fill=NAVY, anchor='mm')
    checker(d, 0, h - 70, w, 22)
    side.save(INSTALLER / 'wizard_image.png')

    # top right of every inner page: the icon
    for size in SMALL_SIZES:
        icon.resize((size, size), Image.LANCZOS).save(INSTALLER / f'wizard_small_{size}.png')


# ---- RecompLauncher --------------------------------------------------------------------------------------------------
def recomplauncher_manifest():
    """recomplauncher.json: Easy Setup with the player's disc, the setup step (am_import --prepare), the settings
    Config.exe and the F1 menu have (automodellista.ini [settings]), saves, logs."""
    def setting(identifier, label, key, choices, default, help_text=None, group=None):
        row = {'id': identifier, 'label': label,
               'choices': [{'label': name, 'set': {f'settings/{key}': value}} for name, value in choices],
               'defaults': {f'settings/{key}': default}}
        if help_text:
            row['help'] = help_text
        if group:
            row['group'] = group
        return row

    settings = [
        setting('scale', 'Render scale', 'AM_RENDER_SCALE',
                [('Match display', 'match'), ('1x (640x480)', '1'), ('2x (1280x960)', '2'), ('3x (1920x1440)', '3'),
                 ('4x (2560x1920)', '4'), ('4.5x (2880x2160)', '4.5'), ('5x (3200x2400)', '5')], 'match',
                "Match display picks the multiple of the Xbox's 640x480 that suits your screen (3x on a 1080p one). "
                'Higher is sharper; costs graphics card time only.'),
        setting('aspect', 'Screen shape', 'AM_ASPECT',
                [('Auto (desktop)', 'auto'), ('4:3 (original)', '4:3'), ('3:2', '3:2'), ('16:10', '16:10'), ('16:9', '16:9'),
                 ('18:9', '18:9'), ('20:9', '20:9'), ('21:9', '21:9'), ('32:9', '32:9')], 'auto',
                "Auto matches your desktop's shape. Widens the 3D view; the menus keep their shape. "
                'Takes effect at the next start.'),
        setting('border', 'Borders', 'AM_BORDER',
                [('Off (black)', 'off')] + [(p.stem.replace('-', ' ').capitalize(), p.stem)
                                            for p in sorted((BORDERS / 'pictures').glob('[!_]*.png'))], 'off',
                'A picture in the black spaces beside the game. Your own go in the borders folder (README.txt there).'),
        setting('hud', 'Race display', 'AM_HUD', [('Screen edges', '1'), ('Centered', '0')], '1',
                'Where the race HUD sits on a wide screen.'),
        setting('aa', 'Anti-aliasing', 'AM_AA', [('Off', 'off'), ('SMAA high', 'smaa_high'), ('SMAA ultra', 'smaa')],
                'off'),
        setting('aniso', 'Texture filtering', 'AM_ANISO',
                [('Off', '0'), ('2x', '2'), ('4x', '4'), ('8x', '8'), ('16x', '16')], '0'),
        setting('texpack', 'Hi-res textures', 'AM_TEX_PACK', [('On', '1'), ('Off', '0')], '1',
                'The 4x texture pack, when it is installed (the texture add-on, or the Setup task).'),
        setting('filter', 'Picture scaling', 'AM_PRESENT_FILTER', [('Smooth', 'linear'), ('Sharp pixels', 'nearest')],
                'linear'),
        setting('fullscreen', 'Display', 'AM_FULLSCREEN', [('Fullscreen', '1'), ('Window', '0')], '1',
                'Borderless fullscreen; Alt+Enter or F11 also switches.'),
        setting('vsync', 'VSync', 'AM_VSYNC', [('On', '1'), ('Off', '0')], '1',
                "Shows each frame on the monitor's refresh: no tearing."),
        setting('keyboard', 'Keyboard play', 'AM_KEYBOARD', [('On', '1'), ('Off', '0')], '1', group='Controls'),
    ]
    return {
        '$schema': 'https://recomplauncher.com/schema/recomplauncher.json',
        'format': 1,
        'name': 'Auto Modellista',
        'repo': REPO,
        'inputs': [{
            'id': 'game',
            'label': 'Your Auto Modellista (USA) Xbox disc image (.iso, .xiso; a full Redump image or a plain XISO), '
                     'or the folder with its files (the one that holds default.xbe).',
            'formats': [{'type': 'file', 'extensions': ['iso', 'xiso']}, {'type': 'folder'}],
            'check': {'file': 'default.xbe', 'xdvdfs': 'default.xbe'},
        }],
        # AppRun (Linux) plays from {install}: it gives the programs that folder (AM_ROOT), so the paths below are
        # the same on both systems, and never Setup's window under the launcher.
        'start': {'program': ['automodellista_recomp.exe', LINUX_APPIMAGE, 'AppRun']},
        'prepare': {
            'program': ['am_import.exe', LINUX_APPIMAGE, 'AppRun'],     # AppRun --prepare runs usr/bin/am_import
            'args': ['--prepare', '{input:game}', '{install}/game'],
            'label': 'Game files from your disc, each checked against the retail disc',
            'done': ['{install}/game/.am-prepared'],
        },
        'config': [{
            'format': 'ini',
            'file': [{'path': '{install}/automodellista.ini'}],
            'new': {key: value for row in settings for key, value in row['defaults'].items()},
        }],
        'settings': settings,
        'saves': ['{install}/SaveData/UDATA'],
        'folders': {
            'saves': [{'path': '{install}/SaveData/UDATA'}],
            'data': [{'path': '{install}/SaveData'}],
            # one log per run, the newest five kept (src/main.c); the launcher sends the newest with a report
            'logs': [{'path': '{install}/SaveData/logs'}],
        },
        'actions': [
            {'id': 'open-saves', 'label': 'Open the save folder', 'open': 'saves'},
            {'id': 'open-data', 'label': 'Open the data folder', 'open': 'data',
             'help': 'Saves, the console identity Setup Insignia saves (Identity) and the logs.'},
            {'id': 'open-logs', 'label': 'Open the logs folder', 'open': 'logs',
             'help': 'One log per run, the newest five kept. Attach the newest to a problem report.'},
        ],
        'system': {'windows': {'version': '10', 'graphics': {'d3d11': '11_0'}},
                   # built on Ubuntu 22.04 (jammy_build.sh); the Vulkan renderer needs 1.1 (src/vk/am_vk.c)
                   'linux': {'glibc': '2.35', 'graphics': {'vulkan': '1.1'}}},
        'looks': {'graphics': 'd3d11', 'lines': 480},
    }


def release_zip(version):
    text = json.dumps(recomplauncher_manifest(), indent=2) + '\n'
    (INSTALLER / 'recomplauncher.json').write_text(text, encoding='utf-8')
    archive = OUTPUT / f'AutoModellista-Recomp-v{version}-Windows-x64.zip'
    with zipfile.ZipFile(archive, 'w', compression=zipfile.ZIP_DEFLATED) as package:
        for name, source in PROGRAMS.items():
            package.write(BUILD / source, name)
        sdl_license = ROOT / 'external' / 'SDL3' / 'LICENSE.txt'
        if sdl_license.is_file():
            package.write(sdl_license, 'SDL3-LICENSE.txt')
        package.write(ROOT / 'LICENSE', 'LICENSE.txt')                          # GPL v3
        package.write(ROOT / 'THIRD-PARTY-NOTICES.md', 'THIRD-PARTY-NOTICES.txt')
        package.write(INSTALLER / 'music' / 'README.md', 'music/README.md')     # custom music: how to add songs
        package.write(BORDERS / 'README.txt', 'borders/README.txt')             # pictures beside the game, and how to add some
        for picture in sorted((BORDERS / 'pictures').glob('*.png')):
            package.write(picture, 'borders/' + picture.name)
        package.writestr('recomplauncher.json', text)
    print(f'RecompLauncher ZIP: {archive}\nSHA-256: {write_sha256(archive)}')


def keep_symbols(version):
    keep = ROOT / 'out' / 'symbols' / version
    keep.mkdir(parents=True, exist_ok=True)
    for exe in PROGRAMS:
        for path in (BUILD / exe, (BUILD / exe).with_suffix('.pdb')):
            if path.is_file():
                shutil.copyfile(path, keep / path.name)
    print(f'Symbols kept in {keep}', flush=True)


def write_sha256(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for block in iter(lambda: f.read(1 << 22), b''):
            h.update(block)
    digest = h.hexdigest()
    path.with_name(path.name + '.sha256').write_text(f'{digest}  {path.name}\n', newline='\n')
    return digest


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--version', required=True)
    ap.add_argument('--skip-build', action='store_true', help='use the programs already in build/Release')
    ap.add_argument('--iscc', help="Inno Setup 6's ISCC.exe, if it is not found by itself")
    ap.add_argument('--json-only', action='store_true', help='print recomplauncher.json and stop')
    a = ap.parse_args()
    if a.json_only:
        sys.stdout.write(json.dumps(recomplauncher_manifest(), indent=2) + '\n')
        return
    if a.iscc:
        os.environ['ISCC_EXE'] = a.iscc
    iscc = find_iscc()
    check_version(a.version)
    if not any((ROOT / 'src' / 'recomp' / 'gen').glob('*.c')) and not any((ROOT / 'src' / 'recomp').glob('recomp_*.c')):
        sys.exit('src/recomp is empty: run the recomp pipeline first (README, Building)')
    if not a.skip_build:
        for target in TARGETS:
            run('cmake', '--build', ROOT / 'build', '--config', 'Release', '--target', target)
    keep_symbols(a.version)
    wizard_images()
    OUTPUT.mkdir(exist_ok=True)
    run(iscc, f'/DAppVersion={a.version}', f'/DBuildDir={BUILD}', INSTALLER / 'automodellista.iss')
    setup = OUTPUT / f'AutoModellista-Recomp-Setup-{a.version}.exe'
    print(f'Setup: {setup}\nSHA-256: {write_sha256(setup)}')
    release_zip(a.version)
    payload = INSTALLER / 'texture_payload.iss'
    if payload.is_file():
        revision = re.search(r'#define TextureVersion "(\d+)"', payload.read_text(encoding='ascii')).group(1)
        run(iscc, f'/DBuildDir={BUILD}', INSTALLER / 'automodellista_textures.iss')
        addon = OUTPUT / f'AutoModellista-Recomp-HiRes-Textures-{revision}-Setup.exe'
        print(f'Texture add-on: {addon}\nSHA-256: {write_sha256(addon)}')
    else:
        print('No texture_payload.iss: no texture task in Setup and no add-on (run build_texture_pack.py first).')


if __name__ == '__main__':
    main()
