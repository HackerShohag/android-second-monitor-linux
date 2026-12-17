#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Md. Abdullah Al Mamun <HackerShohag@outlook.com>
#
# Build libevdi (LGPL-2.1, https://github.com/DisplayLink/evdi) as a static
# library, for `make EVDI=bundled`. The release binaries link it in, so they
# work with whatever libevdi package the distro has, or none. libevdi 1.15
# works with evdi kernel modules 1.9 and later.
#   scripts/libevdi.sh DIR     -> DIR/library/libevdi.a and evdi_lib.h
set -euo pipefail

VER=${EVDI_VERSION:-1.15.1}
DIR=${1:-build/libevdi}

if [ ! -f "$DIR/library/evdi_lib.c" ]; then
    rm -rf "$DIR"
    git clone -q --depth 1 --branch "v$VER" https://github.com/DisplayLink/evdi.git "$DIR"
fi
cd "$DIR/library"
# shellcheck disable=SC2046 # pkg-config prints several flags
for f in evdi_lib evdi_procfs; do
    ${CC:-cc} -O2 -fPIC -std=gnu99 -D_FILE_OFFSET_BITS=64 -I../module \
        $(pkg-config --cflags-only-I libdrm) -c "$f.c" -o "$f.o"
done
rm -f libevdi.a
ar rcs libevdi.a evdi_lib.o evdi_procfs.o
echo "built $DIR/library/libevdi.a (libevdi $VER)"
