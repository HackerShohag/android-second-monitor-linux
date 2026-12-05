#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Md. Abdullah Al Mamun <HackerShohag@outlook.com>
#
# Apply evdi-format-check.patch to every evdi DKMS source tree in /usr/src.
# Without it, GNOME (mutter 49+) can zero-copy a 10-bit AR30 buffer onto the
# evdi output, which evdi cannot scan out: the monitor stays blank.
#   evdi-patch.sh           patch sources only (pacman hook, before DKMS builds)
#   evdi-patch.sh --rebuild patch and rebuild the module for installed kernels
set -euo pipefail

PATCH=${EVDI_PATCH:-/usr/local/lib/evdi-aoa-display/evdi-format-check.patch}
MARK='evdi-aoa-display: only accept formats'

for src in /usr/src/evdi-*/; do
    [ -f "$src/evdi_fb.c" ] || continue
    if grep -q "$MARK" "$src/evdi_fb.c"; then
        echo "evdi-aoa-display: $src already patched"
        continue
    fi
    patch -d "$src" -p1 --forward --silent < "$PATCH"
    echo "evdi-aoa-display: patched $src"
    if [ "${1:-}" = "--rebuild" ]; then
        ver=$(basename "$src"); ver=${ver#evdi-}
        for k in /usr/lib/modules/*/build; do
            k=$(basename "$(dirname "$k")")
            dkms install --force "evdi/$ver" -k "$k" >/dev/null && echo "evdi-aoa-display: rebuilt evdi $ver for $k"
        done
    fi
done
