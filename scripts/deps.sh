#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Md. Abdullah Al Mamun <HackerShohag@outlook.com>
#
# Install what the PC program needs, as listed in the README (used by CI).
#   scripts/deps.sh runtime    to run a release binary
#   scripts/deps.sh build      to build it (with make EVDI=bundled)
# The evdi kernel module itself (evdi-dkms) is not installed here.
set -euo pipefail

mode=${1:-runtime}
. /etc/os-release
case " $ID ${ID_LIKE:-} " in
*" arch "*)
    pkgs=(libusb gstreamer gst-plugins-base gst-plugins-bad gst-plugins-ugly libpipewire)
    [ "$mode" = build ] && pkgs+=(base-devel git libdrm)
    pacman -Sy --noconfirm --needed "${pkgs[@]}"
    ;;
*" debian "* | *" ubuntu "*)
    export DEBIAN_FRONTEND=noninteractive
    apt-get update -q
    pw=libpipewire-0.3-0t64
    apt-cache show "$pw" >/dev/null 2>&1 || pw=libpipewire-0.3-0
    pkgs=(libusb-1.0-0 gstreamer1.0-plugins-base gstreamer1.0-plugins-bad
          gstreamer1.0-plugins-ugly gstreamer1.0-tools "$pw")
    [ "$mode" = build ] && pkgs+=(build-essential pkg-config git ca-certificates
          libusb-1.0-0-dev libgstreamer1.0-dev libgstreamer-plugins-base1.0-dev
          libpipewire-0.3-dev libdrm-dev)
    apt-get install -y -q --no-install-recommends "${pkgs[@]}"
    ;;
*" fedora "*)
    pkgs=(libusb1 gstreamer1 gstreamer1-plugins-base gstreamer1-plugins-bad-free
          gstreamer1-plugin-openh264 pipewire-libs)
    [ "$mode" = build ] && pkgs+=(gcc make pkgconf-pkg-config git libusb1-devel
          gstreamer1-devel gstreamer1-plugins-base-devel pipewire-devel libdrm-devel)
    dnf install -y "${pkgs[@]}"
    ;;
*)
    echo "unsupported distro: $ID" >&2
    exit 1
    ;;
esac
