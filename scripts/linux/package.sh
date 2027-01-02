#!/usr/bin/env bash
# Packs a Linux build into the release archive:
#
#   scripts/linux/package.sh <build dir> [version] [output dir]
#
# out: automodellista-recomp-<version>-linux-x86_64.tar.gz holding one folder with the game, Config, the importer,
# Insignia setup (when built), libSDL3 (the build's, so distributions with an older SDL work; the binaries look
# beside themselves first), the setup and texture scripts, and the notices. No game files: setup.sh copies them
# from the player's own disc.
set -euo pipefail
root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
build="$(cd "${1:?usage: package.sh <build dir> [version] [output dir]}" && pwd)"
v() { sed -n "s/^#define AM_VERSION_$1 *\([0-9]*\).*/\1/p" "$root/src/am_version.h" | head -1; }
version="${2:-$(v MAJOR).$(v MINOR).$(v PATCH)}"
out="${3:-$root/out}"
name="automodellista-recomp-$version-linux-x86_64"
stage="$(mktemp -d)"
dir="$stage/$name"
mkdir -p "$dir/music" "$dir/borders"

for b in automodellista_recomp automodellista_config am_import; do
    [[ -x "$build/$b" ]] || { echo "$build/$b is missing: build it first" >&2; exit 1; }
    install -m 755 "$build/$b" "$dir/"
done
[[ -x "$build/setup_insignia" ]] && install -m 755 "$build/setup_insignia" "$dir/"
strip "$dir"/automodellista_recomp "$dir"/automodellista_config "$dir"/am_import 2>/dev/null || true

# The SDL3 the binaries were linked with.
sdl="$(ldd "$build/automodellista_recomp" | awk '/libSDL3\.so/ { print $3 }')"
[[ -n "$sdl" && -f "$sdl" ]] || { echo "libSDL3 not found for $build/automodellista_recomp" >&2; exit 1; }
install -m 644 "$(readlink -f "$sdl")" "$dir/libSDL3.so.0"

install -m 755 "$root/scripts/linux/setup.sh" "$root/scripts/linux/install-textures.sh" "$dir/"
install -m 644 "$root/tools/installer/texture_payload.iss" "$dir/"
install -m 644 "$root/assets/icon-1024.png" "$dir/icon.png"
install -m 644 "$root/tools/installer/music/README.md" "$dir/music/README.md"
install -m 644 "$root/tools/borders/README.txt" "$root"/tools/borders/pictures/*.png "$dir/borders/"
install -m 644 "$root/docs/linux-player.md" "$dir/README.md"
install -m 644 "$root/LICENSE" "$dir/LICENSE.txt"
install -m 644 "$root/THIRD-PARTY-NOTICES.md" "$dir/THIRD-PARTY-NOTICES.txt"
[[ -f "$root/external/SDL3/LICENSE.txt" ]] && install -m 644 "$root/external/SDL3/LICENSE.txt" "$dir/SDL3-LICENSE.txt"

mkdir -p "$out"
tar -C "$stage" --owner=0 --group=0 --numeric-owner -czf "$out/$name.tar.gz" "$name"
rm -rf "$stage"
( cd "$out" && sha256sum "$name.tar.gz" > "$name.tar.gz.sha256" )
echo "$out/$name.tar.gz"
