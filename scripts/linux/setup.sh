#!/usr/bin/env bash
# First-time setup of the Linux build of Auto Modellista Recomp (the Linux side of the Windows Setup):
#
#   ./setup.sh [disc image or folder]
#
#   1. copies the game's files from your own copy of the disc (an Xbox .iso/.xiso, or a folder with default.xbe)
#      into game/ next to this script, each checked against its pinned size and SHA-256 (am_import);
#   2. adds Auto Modellista and its Config to the desktop's application menu (Steam Deck: Desktop Mode, then
#      "Add to Steam" on the game's entry);
#   3. offers the hi-res texture pack (install-textures.sh, about 770 MB download).
#
# With no argument it asks for the disc image with the desktop's file dialog (zenity or kdialog) when there is one.
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$here"

ask_file() {
    if command -v kdialog >/dev/null 2>&1; then
        kdialog --title "Auto Modellista: your game disc" --getopenfilename "$HOME" \
            "Xbox disc images (*.iso *.xiso *.ISO *.XISO)|All files (*)" 2>/dev/null || true
    elif command -v zenity >/dev/null 2>&1; then
        zenity --file-selection --title="Auto Modellista: your game disc image (.iso)" \
            --file-filter="Xbox disc image | *.iso *.xiso *.ISO *.XISO" 2>/dev/null || true
    fi
}

# ---- 1. game files ---------------------------------------------------------
if [[ -f game/default.xbe && $# -eq 0 ]]; then
    echo "Game files: already in $here/game (run ./setup.sh <disc image> to check or repair them)."
else
    src="${1:-}"
    [[ -z "$src" ]] && src="$(ask_file)"
    if [[ -z "$src" ]]; then
        read -r -p "Path to your Auto Modellista disc image (.iso) or folder: " src
    fi
    [[ -n "$src" ]] || { echo "No disc image given." >&2; exit 2; }
    echo "Copying the game files from $src (each one is checked)..."
    last=""
    set +e                                      # am_import's own exit code is checked below
    ./am_import --prepare "$src" "$here/game" | while read -r tag frac text; do
        [[ "$tag" == progress ]] || continue
        line="$(awk "BEGIN { printf \"%d\", $frac * 100 }")% $text"
        [[ "$line" == "$last" ]] && continue
        last="$line"
        if [[ -t 1 ]]; then printf '\r  %-70s' "$line"; else echo "  $line"; fi
    done
    rc=${PIPESTATUS[0]}
    set -e
    echo
    if [[ $rc -ne 0 ]]; then
        echo "The game files could not be copied (am_import exit $rc). Run it directly for the reason:" >&2
        echo "  ./am_import \"$src\" \"$here/game\"" >&2
        exit "$rc"
    fi
    echo "Game files ready."
fi

# ---- 2. application menu entries ---------------------------------------------
apps="${XDG_DATA_HOME:-$HOME/.local/share}/applications"
mkdir -p "$apps"
icon="$here/icon.png"
cat > "$apps/automodellista-recomp.desktop" <<EOF
[Desktop Entry]
Type=Application
Name=Auto Modellista
Comment=Auto Modellista (Xbox), recompiled
Exec="$here/automodellista_recomp"
Path=$here
Icon=$icon
Terminal=false
Categories=Game;
EOF
cat > "$apps/automodellista-recomp-config.desktop" <<EOF
[Desktop Entry]
Type=Application
Name=Auto Modellista Config
Comment=Video and control settings for Auto Modellista
Exec="$here/automodellista_config"
Path=$here
Icon=$icon
Terminal=false
Categories=Game;Settings;
EOF
if [[ -x "$here/setup_insignia" ]]; then
cat > "$apps/automodellista-recomp-insignia.desktop" <<EOF
[Desktop Entry]
Type=Application
Name=Auto Modellista Insignia Setup
Comment=Xbox Live (Insignia) setup for Auto Modellista
Exec="$here/setup_insignia"
Path=$here
Icon=$icon
Terminal=false
Categories=Game;Settings;
EOF
fi
command -v update-desktop-database >/dev/null 2>&1 && update-desktop-database "$apps" >/dev/null 2>&1 || true
echo "Added Auto Modellista to the application menu."

# ---- 3. hi-res textures ------------------------------------------------------------
if [[ ! -f textures/manifest.txt && -t 0 ]]; then
    read -r -p "Install the hi-res texture pack now (about 770 MB download, 2.1 GB on disk)? [y/N] " yn
    [[ "$yn" == [yY]* ]] && ./install-textures.sh "$here"
fi
echo "Done. Start Auto Modellista from the application menu, or run ./automodellista_recomp here."
