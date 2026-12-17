#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Md. Abdullah Al Mamun <HackerShohag@outlook.com>
#
# Check that a built PC program can run here (used by CI): it starts, no
# library is missing, and the GStreamer elements of its encoder pipeline exist
# and encode a test video.
#   scripts/smoke-test.sh [build/evdi-aoa-display]
set -euo pipefail

bin=${1:-build/evdi-aoa-display}
missing=$(ldd "$bin" | awk '/not found/ {print $1}')
[ -z "$missing" ] || { echo "missing libraries: $missing" >&2; exit 1; }
"$bin" --version

if gst-inspect-1.0 x264enc >/dev/null 2>&1; then
    enc=x264enc
elif gst-inspect-1.0 openh264enc >/dev/null 2>&1; then
    enc=openh264enc
else
    echo "no H.264 encoder (x264enc or openh264enc)" >&2
    exit 1
fi
for e in appsrc appsink videoconvert h264parse; do
    gst-inspect-1.0 "$e" >/dev/null || { echo "missing GStreamer element $e" >&2; exit 1; }
done
gst-launch-1.0 -q videotestsrc num-buffers=30 \
    ! video/x-raw,format=BGRx,width=1280,height=720,framerate=60/1 \
    ! videoconvert ! video/x-raw,format=I420 ! "$enc" \
    ! video/x-h264,profile=constrained-baseline ! h264parse ! fakesink
echo "smoke test passed: $("$bin" --version), encoder $enc"
