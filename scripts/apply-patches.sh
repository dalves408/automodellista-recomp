#!/usr/bin/env bash
# Linux/macOS twin of apply-patches.ps1: applies patches/*.patch to the
# xboxrecomp submodule in name order, skipping any already applied.
set -u
root="$(cd "$(dirname "$0")/.." && pwd)"
sub="$root/external/xboxrecomp"
for p in $(ls "$root"/patches/*.patch | sort); do
    n="$(basename "$p")"
    if git -C "$sub" apply --reverse --check "$p" 2>/dev/null; then echo "$n: already applied."; continue; fi
    if ! git -C "$sub" apply --whitespace=nowarn "$p"; then
        echo "$n failed to apply (is the submodule at the pinned commit 3eb5746?)" >&2; exit 1
    fi
    echo "$n: applied."
done
