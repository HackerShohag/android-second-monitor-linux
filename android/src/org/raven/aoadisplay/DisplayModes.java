/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 Md. Abdullah Al Mamun <HackerShohag@outlook.com>
 */
package org.raven.aoadisplay;

import android.media.MediaCodecInfo;
import android.media.MediaCodecList;
import android.util.Log;

import java.util.ArrayList;
import java.util.Collections;
import java.util.Comparator;
import java.util.List;

/**
 * The resolutions offered to the PC (shown in its display settings): the
 * panel's native size first, then a ladder in the panel's aspect ratio plus
 * common 16:9 sizes, from 360p up to the largest the H.264 decoder can play.
 */
final class DisplayModes {
    private static final int MAX_MODES = 20;   // host EDID limit
    private static final int MIN_HEIGHT = 360;
    // GNOME Settings hides modes narrower than ~720 px, so the small sizes
    // that matter on a phone sit between 720 and 960 wide.
    private static final int[] LADDER = {
        360, 414, 432, 450, 480, 540, 600, 720, 768, 900, 1080, 1200, 1440, 2160,
    };
    private static final int[][] WIDE = {
        { 640, 360 }, { 736, 414 }, { 768, 432 }, { 800, 450 }, { 854, 480 }, { 1280, 720 },
        { 1600, 900 }, { 1920, 1080 }, { 2560, 1440 }, { 3840, 2160 },
    };

    private DisplayModes() {}

    /** @return modes as {w0, h0, w1, h1, ...}, native (landscape) first */
    static int[] forPanel(int nativeW, int nativeH) {
        MediaCodecInfo.VideoCapabilities caps = decoderCaps();
        List<int[]> out = new ArrayList<>();
        add(out, caps, even(nativeW), even(nativeH), true);

        List<int[]> rest = new ArrayList<>();
        for (int h : LADDER) add(rest, caps, even(Math.round(h * (float) nativeW / nativeH)), h, false);
        for (int[] m : WIDE) add(rest, caps, m[0], m[1], false);
        Collections.sort(rest, new Comparator<int[]>() {
            @Override
            public int compare(int[] a, int[] b) { return Long.compare((long) b[0] * b[1], (long) a[0] * a[1]); }
        });
        for (int[] m : rest) {
            boolean dup = false;
            for (int[] o : out) dup |= o[1] == m[1] && Math.abs(o[0] - m[0]) <= 8; // e.g. 852 vs 854
            if (!dup) out.add(m);
        }
        // too many: drop from the middle, keeping native, the largest and the smallest
        while (out.size() > MAX_MODES) out.remove(out.size() / 2);

        int[] r = new int[out.size() * 2];
        StringBuilder sb = new StringBuilder("modes:");
        for (int i = 0; i < out.size(); i++) {
            r[2 * i] = out.get(i)[0];
            r[2 * i + 1] = out.get(i)[1];
            sb.append(' ').append(r[2 * i]).append('x').append(r[2 * i + 1]);
        }
        Log.i(MainActivity.TAG, sb.toString());
        return r;
    }

    private static void add(List<int[]> out, MediaCodecInfo.VideoCapabilities caps, int w, int h, boolean force) {
        if (h < MIN_HEIGHT || w < h || w > 4094 || h > 4094) {
            if (!force) return;
        } else if (caps != null && !force && !supported(caps, w, h)) {
            return;
        }
        out.add(new int[] { w, h });
    }

    private static boolean supported(MediaCodecInfo.VideoCapabilities caps, int w, int h) {
        try {
            return caps.areSizeAndRateSupported(w, h, 30);
        } catch (IllegalArgumentException e) {
            return false;
        }
    }

    /** Capabilities of the decoder Session will pick: hardware if any, else software. */
    private static MediaCodecInfo.VideoCapabilities decoderCaps() {
        MediaCodecInfo.VideoCapabilities sw = null;
        int n = MediaCodecList.getCodecCount();
        for (int i = 0; i < n; i++) {
            MediaCodecInfo info = MediaCodecList.getCodecInfoAt(i);
            if (info.isEncoder()) continue;
            boolean avc = false;
            for (String t : info.getSupportedTypes()) avc |= t.equalsIgnoreCase("video/avc");
            if (!avc) continue;
            MediaCodecInfo.VideoCapabilities c;
            try {
                c = info.getCapabilitiesForType("video/avc").getVideoCapabilities();
            } catch (RuntimeException e) {
                continue;
            }
            if (c == null) continue;
            String name = info.getName();
            if (Session.isSoftware(name)) {
                if (sw == null) sw = c;
            } else {
                return c;
            }
        }
        return sw;
    }

    private static int even(int v) { return v & ~1; }
}
