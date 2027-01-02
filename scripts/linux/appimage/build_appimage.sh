#!/bin/bash
# build_appimage.sh [out dir]: pack the Linux programs as AutoModellista-Recomp-<version>-x86_64.AppImage (+ .zsync),
# and the same folder as AutoModellista-Recomp-v<version>-Linux-x64.tar.gz (RecompLauncher's Linux release; both carry
# recomplauncher.json at the top).
# Build first with jammy_build.sh (Ubuntu 22.04 chroot, glibc 2.35: runs on distros from 2022 on and SteamOS 3).
# Run as root in WSL (or any Linux with the chroot). Needs appimagetool + its runtime (APPIMAGETOOL /
# APPIMAGE_RUNTIME, default /root/tools), patchelf, ImageMagick (convert) and zsyncmake.
#
# Inside: usr/bin/{automodellista_recomp, automodellista_config, am_import, setup_insignia, 7zz}, usr/lib/libSDL3.so.0
# found through RPATH $ORIGIN/../lib, AppRun (plays, or opens Setup), usr/share/automodellista-recomp/setup.py
# (Setup: a Tk window, or headless with --install) run by usr/python (Python 3.12 + Tk from the chroot,
# bundle_python.py: the system needs neither), the .desktop file and icon.
# As NHL Hitz Pro's AppImage (the AppImage catalog's rules): nothing may need a glibc newer than 2.35 (checked
# below); no "linux" in the file name; update information embedded (-u) with the .zsync released beside the
# AppImage. Not bundled: the Vulkan loader and GPU drivers, libstdc++, X11/Wayland/PipeWire (SDL3 opens them).
#   JAMMY  the chroot (/root/jammy)   AM_BUILD  the build folder inside it (/root/amjammy)
#   SDL3_LIB  libSDL3.so.0 (the chroot's SDL3 build)   SEVENZIP  the 7zz to bundle (7-Zip 23.01 for Linux)
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
SRC=$(cd "$HERE/../../.." && pwd)
J=${JAMMY:-/root/jammy}
B=$J${AM_BUILD:-/root/amjammy}
OUT=${1:-/root/amout}
TOOL=${APPIMAGETOOL:-/root/tools/appimagetool-x86_64.AppImage}
RUNTIME=${APPIMAGE_RUNTIME:-/root/tools/runtime-x86_64}
PATCHELF=${PATCHELF:-$(command -v patchelf || echo "$J/usr/bin/patchelf")}
SDL3=${SDL3_LIB:-$J/root/b/SDL3-3.4.20/build/libSDL3.so.0}
SEVENZIP=${SEVENZIP:-$J/root/vx/squashfs-root/bin/7zz}
VER=$(tr -d '\r' < "$SRC/src/am_version.h" | sed -n 's/^#define AM_VERSION_STR *"\(.*\)"/\1/p')
[ -n "$VER" ] || { echo "no version in src/am_version.h"; exit 1; }
NAME=AutoModellista-Recomp-$VER-x86_64.AppImage
UPDATE_INFO='gh-releases-zsync|dalves408|automodellista-recomp|latest|AutoModellista-Recomp-*-x86_64.AppImage.zsync'
# appimagetool makes the .zsync with zsyncmake: the system's, else the chroot's
if ! command -v zsyncmake >/dev/null && [ -x "$J/usr/bin/zsyncmake" ]; then
    ZB=$(mktemp -d); ln -s "$J/usr/bin/zsyncmake" "$ZB/zsyncmake"; PATH=$PATH:$ZB
fi
command -v zsyncmake >/dev/null || { echo "zsyncmake missing (apt install zsync)"; exit 1; }
command -v convert >/dev/null || { echo "ImageMagick (convert) missing"; exit 1; }
for f in "$B/automodellista_recomp" "$B/automodellista_config" "$B/am_import" "$B/setup_insignia" "$TOOL" "$RUNTIME" \
         "$PATCHELF" "$SDL3" "$SEVENZIP" "$HERE/setup.py"; do
    [ -e "$f" ] || { echo "missing: $f"; exit 1; }
done

A=$(mktemp -d)/AutoModellista-Recomp.AppDir
trap 'rm -rf "$(dirname "$A")"' EXIT
S="$A/usr/share/automodellista-recomp"
mkdir -p "$A/usr/bin" "$A/usr/lib" "$S" "$A/usr/share/doc/automodellista-recomp"

cp "$B/automodellista_recomp" "$B/automodellista_config" "$B/am_import" "$B/setup_insignia" "$A/usr/bin/"
strip "$A/usr/bin/"*
cp "$SEVENZIP" "$A/usr/bin/7zz"
# a 7zz built as a loader reads every archive format from the 7z.so beside it (without it: "Cannot open the file as
# archive"); 7-Zip.org's own 7zz has no such file
[ -f "$(dirname "$SEVENZIP")/7z.so" ] && cp "$(dirname "$SEVENZIP")/7z.so" "$A/usr/bin/7z.so"
"$A/usr/bin/7zz" i 2>/dev/null | grep -q "LZMA2" || { echo "the bundled 7zz cannot read .7z archives (no 7z.so?)"; exit 1; }
cp -L "$SDL3" "$A/usr/lib/libSDL3.so.0"
strip --strip-unneeded "$A/usr/lib/"*.so* 2>/dev/null || true
for f in automodellista_recomp automodellista_config am_import setup_insignia; do
    "$PATCHELF" --set-rpath '$ORIGIN/../lib' "$A/usr/bin/$f"
done

# Setup: the window, the texture pack's pins, the music folder's README, the version and the icon
tr -d '\r' < "$HERE/setup.py" > "$S/setup.py"
cp "$SRC/tools/installer/texture_payload.iss" "$SRC/tools/installer/music/README.md" "$S/"
mv "$S/README.md" "$S/music-README.md"
mkdir -p "$S/borders"; cp "$SRC/tools/borders/README.txt" "$SRC"/tools/borders/pictures/*.png "$S/borders/"
cp "$SRC/assets/icon-1024.png" "$S/icon.png"
# Steam library artwork for the non-Steam game Setup adds (grid/<id>p.png and friends): from the README banner
mkdir -p "$S/steam"
T=$(mktemp -d)
convert "$SRC/docs/images/banner.jpg" -crop 920x450+340+0 +repage "$T/logo.png"
convert -size 920x450 xc:black -fill white -draw "roundrectangle 50,45 870,405 80,80" -blur 0x40 "$T/mask.png"
convert "$T/logo.png" "$T/mask.png" -alpha off -compose CopyOpacity -composite -resize 600x "$T/logo_a.png"
convert "$SRC/docs/images/banner.jpg" -crop 300x450+0+0 +repage -resize 600x900^ -gravity center -extent 600x900 \
    -blur 0x4 "$T/bg.png"
convert "$SRC/assets/icon-1024.png" -resize 190x190 "$T/icon.png"
convert "$T/bg.png" "$T/logo_a.png" -gravity center -geometry +0-60 -composite \
    "$T/icon.png" -gravity south -geometry +0+70 -composite "$S/steam/portrait.png"
convert "$SRC/docs/images/banner.jpg" -resize 920x430^ -gravity center -extent 920x430 "$S/steam/wide.png"
convert "$SRC/docs/images/banner.jpg" -resize 1920x620^ -gravity center -extent 1920x620 "$S/steam/hero.png"
convert "$SRC/assets/icon-1024.png" -resize 512x512 "$S/steam/logo.png"
rm -rf "$T"
echo "$VER" > "$S/version"
# Python 3.12 + Tk, made inside the chroot (its ldd sees the chroot's libraries)
mkdir -p "$J/tmp/ampy"
tr -d '\r' < "$HERE/bundle_python.py" > "$J/tmp/ampy/bundle_python.py"
chroot "$J" /usr/bin/python3.12 /tmp/ampy/bundle_python.py /tmp/ampy/out
cp -a "$J/tmp/ampy/out" "$A/usr/python"
rm -rf "$J/tmp/ampy"

# licenses: the game's, and those of what travels with it
D="$A/usr/share/doc/automodellista-recomp"
cp "$SRC/LICENSE" "$D/LICENSE.txt"
cp "$SRC/THIRD-PARTY-NOTICES.md" "$D/THIRD-PARTY-NOTICES.txt"
[ -f "$SRC/external/SDL3/LICENSE.txt" ] && cp "$SRC/external/SDL3/LICENSE.txt" "$D/SDL3-LICENSE.txt"
cat > "$D/BUNDLED.txt" <<'TXT'
Bundled in this AppImage:
- SDL3 3.4: zlib license (SDL3-LICENSE.txt).
- Python 3.12 with Tcl/Tk 8.6 (Ubuntu 22.04 packages), for the Setup window: Python Software Foundation License;
  Tcl/Tk license (usr/python/LICENSES).
- 7-Zip 23.01 (7zz), to unpack the optional hi-res texture pack: GNU LGPL with the unRAR restriction; Igor Pavlov.
  Source: https://www.7-zip.org/
TXT

# RecompLauncher reads /recomplauncher.json from the AppImage (and from the top of the tarball): the same file as the
# Windows ZIP's, from tools/installer/build_release.py
python3 "$SRC/tools/installer/build_release.py" --version "$VER" --json-only > "$A/recomplauncher.json"
python3 -c 'import json,sys; m=json.load(open(sys.argv[1]))
for s in ("start", "prepare"): assert any(p.endswith(".AppImage") for p in m[s]["program"]), s' \
    "$A/recomplauncher.json" || { echo "recomplauncher.json: no AppImage in start/prepare"; exit 1; }

tr -d '\r' < "$HERE/AppRun" > "$A/AppRun"
chmod 755 "$A/AppRun" "$A/usr/bin/"*
chmod 644 "$A/usr/bin/7z.so" 2>/dev/null || true
convert "$SRC/assets/icon-1024.png" -resize 256x256 "$A/automodellista-recomp.png"
cat > "$A/automodellista-recomp.desktop" <<'DESK'
[Desktop Entry]
Type=Application
Name=Auto Modellista
Comment=Auto Modellista Recomp
Exec=AppRun
Icon=automodellista-recomp
Terminal=false
Categories=Game;
DESK

# no program or library may need a glibc newer than Ubuntu 22.04's (2.35)
bad=$(find "$A" -type f -exec sh -c 'head -c 4 "$1" | grep -q "ELF" && readelf --version-info -W "$1" 2>/dev/null |
      grep -o "GLIBC_2\.[0-9]*" | sort -t. -k2 -n -u | tail -n 1 | awk -v f="$1" -F. "\$2 > 35 {print \$0\": \"f}"' _ {} \;)
[ -z "$bad" ] || { echo "needs a glibc newer than 2.35 (build in the jammy chroot):"; echo "$bad"; exit 1; }

mkdir -p "$OUT"
rm -f "$OUT"/AutoModellista-Recomp-*x86_64.AppImage "$OUT"/AutoModellista-Recomp-*x86_64.AppImage.zsync \
      "$OUT"/AutoModellista-Recomp-*-Linux-x64.tar.gz "$OUT"/AutoModellista-Recomp-*-Linux-x64.tar.gz.sha256
(cd "$OUT" && ARCH=x86_64 "$TOOL" --appimage-extract-and-run --no-appstream --runtime-file "$RUNTIME" \
    -u "$UPDATE_INFO" "$A" "$OUT/$NAME")
[ -f "$OUT/$NAME.zsync" ] || { echo "$NAME.zsync was not made"; exit 1; }
(cd "$OUT" && sha256sum "$NAME" > "$NAME.sha256")
# RecompLauncher's Linux release is a tarball and an AppImage of the same folder (its guide, "Releases that install
# cleanly"): the AppDir's files at the top, recomplauncher.json beside AppRun
TGZ=AutoModellista-Recomp-v$VER-Linux-x64.tar.gz
(cd "$A" && tar --owner=0 --group=0 --numeric-owner -czf "$OUT/$TGZ" $(ls -A))
(cd "$OUT" && sha256sum "$TGZ" > "$TGZ.sha256")
ls -la "$OUT/$NAME" "$OUT/$NAME.zsync" "$OUT/$TGZ"
