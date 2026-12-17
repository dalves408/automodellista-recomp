#!/bin/bash
# jammy_build.sh: build the Linux programs in an Ubuntu 22.04 chroot (glibc 2.35), so the AppImage runs on distros
# from 2022 on, SteamOS included. Run as root in WSL (or any Linux with the chroot); then build_appimage.sh.
#
# The chroot needs clang-15, cmake (3.22+), ninja, python3 and SDL3 3.4.x built in it. Vulkan is loaded at run time
# (volk), so no Vulkan loader is linked.
#   JAMMY      the chroot (default /root/jammy)
#   AM_SRC     this repository as the chroot sees it (default: this script's checkout, through /mnt/c)
#   AM_SDL3    SDL3's CMake folder inside the chroot (default /root/b/SDL3-3.4.20/build)
#   AM_BUILD   the build folder inside the chroot (default /root/amjammy)
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
J=${JAMMY:-/root/jammy}
AM_SRC=${AM_SRC:-$(cd "$HERE/../../.." && pwd)}
AM_SDL3=${AM_SDL3:-/root/b/SDL3-3.4.20/build}
AM_BUILD=${AM_BUILD:-/root/amjammy}
case "$AM_SRC" in /mnt/*) mountpoint -q "$J/mnt/c" || mount --bind /mnt/c "$J/mnt/c" ;; esac
mountpoint -q "$J/proc" || mount -t proc proc "$J/proc"
mountpoint -q "$J/dev" || mount --bind /dev "$J/dev"
chroot "$J" env AM_SRC="$AM_SRC" AM_SDL3="$AM_SDL3" B="$AM_BUILD" bash -c '
set -e
[ -f "$AM_SRC/src/recomp/gen/recomp_0000.c" ] || { echo "no generated code in $AM_SRC/src/recomp/gen (scripts/regen.ps1)"; exit 1; }
[ -f "$B/build.ninja" ] || cmake -S "$AM_SRC" -B "$B" -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_C_COMPILER=clang-15 -DCMAKE_CXX_COMPILER=clang++-15 -DSDL3_DIR="$AM_SDL3" \
    > "$B.config.log" 2>&1 || { tail -30 "$B.config.log"; exit 1; }
ninja -C "$B" automodellista_recomp am_config am_import am_setup_insignia > "$B.build.log" 2>&1 ||
    { grep -E "error:|undefined reference|FAILED" "$B.build.log" | head -30; exit 1; }
for f in automodellista_recomp automodellista_config am_import setup_insignia; do
    printf "%-24s %s\n" "$f" "$(objdump -T "$B/$f" | grep -oE "GLIBC_[0-9.]+" | sort -Vu | tail -1)"
done
'
