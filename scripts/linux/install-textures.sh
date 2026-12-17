#!/usr/bin/env bash
# Installs (or updates) the hi-res texture pack into a Linux install of Auto Modellista Recomp: the Linux side
# of the Windows texture Setup (tools/installer/automodellista_textures.iss and texture_download.c).
#
#   ./install-textures.sh [game folder]        (default: the folder this script is in)
#   ./install-textures.sh --repair [folder]    (reinstall even when the pack looks current)
#
# The parts come from the textures-<n> release, or from texture-*.bin files placed beside this script. Every part
# is checked against its pinned size and SHA-256 (texture_payload.iss, the same pins Setup compiles in) before it is
# extracted, and the extracted folder against the pack's manifest before it replaces textures/. An interrupted
# download resumes on the next run (SaveData/Downloads). When the previous revision is installed only the small
# update is downloaded.
#
# Needs: curl, sha256sum, and 7z / 7za / 7zz or bsdtar (SteamOS has bsdtar).
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
repair=0
if [[ "${1:-}" == "--repair" ]]; then repair=1; shift; fi
game="${1:-$here}"
game="$(cd "$game" && pwd)"
payload="$here/texture_payload.iss"
[[ -f "$payload" ]] || payload="$game/texture_payload.iss"
[[ -f "$payload" ]] || { echo "texture_payload.iss not found beside this script" >&2; exit 2; }

pin() { tr -d '\r' < "$payload" | sed -n "s/^#define $1 \"\{0,1\}\([^\"]*\)\"\{0,1\}[[:space:]]*$/\1/p" | head -1; }

version="$(pin TextureVersion)"
manifest_sha="$(pin TextureManifestSHA256)"
parts="$(pin TexturePartCount)"
[[ "$parts" =~ ^[0-9]+$ && -n "$manifest_sha" ]] || { echo "texture_payload.iss could not be read" >&2; exit 2; }
base_sha="$(pin TextureBaseManifestSHA256)"
patch_url="$(pin TexturePatchURL)"
patch_sha="$(pin TexturePatchSHA256)"
patch_bytes="$(pin TexturePatchBytes)"
patch_name="$(pin TexturePatchName)"

saves="SaveData"
if [[ -f "$game/automodellista.ini" ]]; then
    s="$(sed -n 's/^saves=\(.*\)$/\1/p' "$game/automodellista.ini" | head -1 | tr -d '\r')"
    [[ -n "$s" ]] && saves="$s"
fi
[[ "$saves" == /* ]] && cache="$saves/Downloads" || cache="$game/$saves/Downloads"
mkdir -p "$cache"
dest="$game/textures"

need() { command -v "$1" >/dev/null 2>&1; }
need curl || { echo "curl is needed" >&2; exit 2; }
need sha256sum || { echo "sha256sum is needed" >&2; exit 2; }
extract() {   # <archive> <into>
    mkdir -p "$2"
    if need 7z; then 7z x -y -bd -o"$2" "$1" >/dev/null
    elif need 7zz; then 7zz x -y -bd -o"$2" "$1" >/dev/null
    elif need 7za; then 7za x -y -bd -o"$2" "$1" >/dev/null
    elif need bsdtar; then bsdtar -xf "$1" -C "$2"
    else echo "7z (p7zip) or bsdtar is needed to extract the pack" >&2; exit 2; fi
}
sha_of() { sha256sum "$1" | cut -d' ' -f1; }

# <url> <name> <bytes> <sha256>: a checked part in the cache (or beside this script); prints its path.
fetch() {
    local url="$1" name="$2" bytes="$3" sha="$4" out="$cache/$2"
    if [[ -f "$here/$name" && "$(stat -c %s "$here/$name")" == "$bytes" ]]; then
        echo "Checking $name (beside this script)..." >&2
        [[ "$(sha_of "$here/$name")" == "$sha" ]] && { echo "$here/$name"; return; }
        echo "$here/$name is damaged; downloading it instead" >&2
    fi
    if [[ -f "$out" && "$(stat -c %s "$out")" == "$bytes" && "$(sha_of "$out")" == "$sha" ]]; then
        echo "$out"; return
    fi
    echo "Downloading $name ($((bytes / 1000000)) MB; an interrupted download resumes)..." >&2
    curl -fL --retry 5 --retry-delay 3 -C - -o "$out.partial" "$url" >&2
    if [[ "$(stat -c %s "$out.partial")" != "$bytes" || "$(sha_of "$out.partial")" != "$sha" ]]; then
        rm -f "$out.partial"
        echo "$name did not match its pinned size and SHA-256; it was deleted. Run this again." >&2
        exit 5
    fi
    mv -f "$out.partial" "$out"
    echo "$out"
}

# Every file a manifest ("<sha256> <bytes> <path>") lists, in <dir>.
check_manifest() {   # <dir> [only these paths: file]
    (cd "$1" && awk '{ p = $0; sub(/^[^ ]+ [^ ]+ /, "", p); print $1 "  " p }' manifest.txt \
        | { if [[ -n "${2:-}" ]]; then grep -F -f "$2"; else cat; fi; } | sha256sum --quiet -c -) >&2
}

current=""
[[ -f "$dest/manifest.txt" ]] && current="$(sha_of "$dest/manifest.txt")"
if [[ "$current" == "$manifest_sha" && $repair == 0 ]]; then
    echo "Texture pack revision $version is already installed in $dest."
    exit 0
fi

work="$cache/extract"
rm -rf "$work"
if [[ -n "$current" && -n "$patch_url" && $repair == 0 && "$current" == "$base_sha" ]]; then
    echo "Texture pack revision $(pin TexturePatchFrom) found: updating it to revision $version."
    arc="$(fetch "$patch_url" "$patch_name" "$patch_bytes" "$patch_sha")"
    extract "$arc" "$work"
    src="$work/textures"
    [[ -f "$src/manifest.txt" && "$(sha_of "$src/manifest.txt")" == "$manifest_sha" ]] \
        || { echo "The update's manifest is not the pinned one." >&2; exit 5; }
    (cd "$src" && find . -type f ! -name manifest.txt | sed 's|^\./||') > "$work/list"
    check_manifest "$src" "$work/list" || { echo "A file in the update is damaged." >&2; exit 5; }
    while IFS= read -r f; do
        mkdir -p "$dest/$(dirname "$f")"
        mv -f "$src/$f" "$dest/$f"
    done < "$work/list"
    mv -f "$src/manifest.txt" "$dest/manifest.txt"        # last: the folder is this revision only now
else
    echo "Installing texture pack revision $version ($(pin TextureFileCount) textures, about $(( $(pin TextureExtractedBytes) / 1000000 )) MB)."
    for ((i = 1; i <= parts; i++)); do
        arc="$(fetch "$(pin TextureURL$i)" "$(printf 'texture-%02d.bin' "$i")" "$(pin TextureBytes$i)" "$(pin TextureSHA256$i)")"
        echo "Extracting part $i of $parts..."
        extract "$arc" "$work"
    done
    src="$work/textures"
    [[ -f "$src/manifest.txt" && "$(sha_of "$src/manifest.txt")" == "$manifest_sha" ]] \
        || { echo "The pack's manifest is not the pinned one." >&2; exit 5; }
    echo "Checking every texture..."
    check_manifest "$src" || { echo "A texture in the pack is damaged." >&2; exit 5; }
    rm -rf "$dest.old"
    [[ -d "$dest" ]] && mv "$dest" "$dest.old"
    mv "$src" "$dest"
    rm -rf "$dest.old"
fi
rm -rf "$work"
if [[ ! -f "$dest/manifest.txt" || "$(sha_of "$dest/manifest.txt")" != "$manifest_sha" ]]; then
    echo "The texture pack was not installed (its manifest is missing or not revision $version)." >&2
    exit 5
fi
echo "Done: texture pack revision $version is in $dest. Hi-res textures can be turned off in Config (video page)."
echo "The downloaded parts are kept in $cache to repair the pack later; delete them to free the space."
