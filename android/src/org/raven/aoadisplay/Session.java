/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 Md. Abdullah Al Mamun <HackerShohag@outlook.com>
 */
package org.raven.aoadisplay;

import android.media.AudioAttributes;
import android.media.AudioFormat;
import android.media.AudioManager;
import android.media.AudioTrack;
import android.media.MediaCodec;
import android.media.MediaCodecInfo;
import android.media.MediaCodecList;
import android.media.MediaFormat;
import android.os.ParcelFileDescriptor;
import android.os.SystemClock;
import android.util.Log;
import android.view.Surface;

import java.io.EOFException;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.ByteBuffer;
import java.nio.charset.Charset;
import java.util.concurrent.ArrayBlockingQueue;
import java.util.concurrent.TimeUnit;

/** One accessory connection: protocol I/O plus the H.264 decoder. See host/protocol.h. */
final class Session implements Runnable {
    interface Listener {
        void onFirstFrame(Session s);
        void onStreamSize(Session s, int width, int height);
        void onEnded(Session s, boolean hostGoodbye);
    }

    private static final String TAG = MainActivity.TAG;
    private static final int MAGIC = 0x45414F31;
    private static final int HDR = 12;
    private static final int MSG_CONFIG = 0x01, MSG_VIDEO = 0x02, MSG_PING = 0x03, MSG_GOODBYE = 0x04;
    private static final int MSG_AUDIO_CONFIG = 0x05, MSG_AUDIO = 0x06;
    private static final int MSG_HELLO = 0x81, MSG_KEYFRAME = 0x82, MSG_BYE = 0x83;
    /** MSG_BYE reasons: keep the link (screen off), or give the phone back
     *  to normal USB (the user closed or left the app). */
    static final int BYE_NONE = 0, BYE_PAUSED = 1, BYE_LEFT = 2;
    private static final int FLAG_KEYFRAME = 0x01;
    private static final int PROTO_VERSION = 2;
    private static final int HELLO_AUDIO = 0x01;
    private static final int MAX_PAYLOAD = 16 << 20;

    private final ParcelFileDescriptor pfd;
    private final Surface surface;
    private final Listener listener;
    private final int width, height, xdpi, ydpi;
    private final String name, description;
    private final int[] modes;

    private final Object codecLock = new Object();
    private final Object writeLock = new Object();
    private volatile boolean running = true;
    private FileOutputStream out;
    private MediaCodec codec;
    private Thread drainer;
    private int streamW = 960, streamH = 540;
    private boolean waitKeyframe = true;
    private boolean firstFrame;
    private long pts;
    private long lastKeyRequest, lastHello;

    // audio: the reader thread queues PCM, the player thread feeds AudioTrack
    private final ArrayBlockingQueue<byte[]> audioQueue = new ArrayBlockingQueue<>(16); // ~320 ms
    private Thread player;
    private int audioRate, audioChannels;

    Session(ParcelFileDescriptor pfd, Surface surface, Listener listener,
            int width, int height, int xdpi, int ydpi, String name, String description, int[] modes) {
        this.pfd = pfd;
        this.surface = surface;
        this.listener = listener;
        this.width = width;
        this.height = height;
        this.xdpi = xdpi;
        this.ydpi = ydpi;
        this.name = name;
        this.description = description;
        this.modes = modes;
    }

    void start() {
        new Thread(this, "aoa-reader").start();
    }

    /** Called from the UI thread; returns once the decoder no longer touches the surface. */
    void stop(final int bye) {
        if (!running) return;
        running = false;
        if (bye != BYE_NONE) {
            Thread t = new Thread(new Runnable() {
                @Override
                public void run() { send(MSG_BYE, new byte[] { (byte) bye }, 1); }
            });
            t.setDaemon(true);
            t.start();
            try { t.join(300); } catch (InterruptedException ignored) {}
        }
        releaseCodec();
        stopAudio();
        closeQuietly();
    }

    @Override
    public void run() {
        boolean goodbye = false;
        try {
            InputStream in = new AccessoryInputStream(new FileInputStream(pfd.getFileDescriptor()));
            out = new FileOutputStream(pfd.getFileDescriptor());
            sendHello();
            byte[] hdr = new byte[HDR];
            byte[] buf = new byte[512 * 1024];
            while (running) {
                readHeader(in, hdr);
                int type = hdr[4] & 0xff;
                int flags = hdr[5] & 0xff;
                int len = getInt(hdr, 8);
                if (len < 0 || len > MAX_PAYLOAD) continue;
                if (len > buf.length) buf = new byte[len + len / 2];
                readFully(in, buf, len);

                switch (type) {
                    case MSG_CONFIG:
                        releaseCodec();
                        streamW = getShort(buf, 0);
                        streamH = getShort(buf, 2);
                        Log.i(TAG, "stream " + streamW + "x" + streamH);
                        listener.onStreamSize(this, streamW, streamH);
                        break;
                    case MSG_VIDEO:
                        feed(buf, len, (flags & FLAG_KEYFRAME) != 0);
                        break;
                    case MSG_PING:
                        // flag 1: host is waiting for HELLO (it thinks we went away)
                        if ((flags & 1) != 0 && SystemClock.uptimeMillis() - lastHello > 1500) {
                            releaseCodec();
                            sendHello();
                        }
                        break;
                    case MSG_AUDIO_CONFIG:
                        if (len >= 6) startAudio(getInt(buf, 0), buf[4] & 0xff, buf[5] & 0xff);
                        break;
                    case MSG_AUDIO:
                        if (player != null && len > 0) {
                            byte[] pcm = new byte[len];
                            System.arraycopy(buf, 0, pcm, 0, len);
                            if (!audioQueue.offer(pcm)) {       // player behind: drop the oldest
                                audioQueue.poll();
                                audioQueue.offer(pcm);
                            }
                        }
                        break;
                    case MSG_GOODBYE:
                        goodbye = true;
                        running = false;
                        break;
                    default:
                        break;
                }
            }
        } catch (IOException e) {
            if (running) Log.i(TAG, "accessory closed: " + e.getMessage());
        } finally {
            running = false;
            releaseCodec();
            stopAudio();
            closeQuietly();
            listener.onEnded(this, goodbye);
        }
    }

    // ------------------------------------------------------------------ decoder

    private void feed(byte[] buf, int len, boolean key) {
        synchronized (codecLock) {
            if (!running) return;
            if (waitKeyframe && !key) {
                requestKeyframe();
                return;
            }
            if (codec == null && !createCodec(buf, len)) {
                requestKeyframe();
                return;
            }
            waitKeyframe = false;
            try {
                int idx = codec.dequeueInputBuffer(200000);
                ByteBuffer ib = idx >= 0 ? codec.getInputBuffer(idx) : null;
                if (ib == null || ib.capacity() < len) {
                    if (idx >= 0) codec.queueInputBuffer(idx, 0, 0, pts, 0);
                    Log.w(TAG, "decoder busy, dropping frame");
                    waitKeyframe = true;
                    requestKeyframe();
                    return;
                }
                ib.clear();
                ib.put(buf, 0, len);
                codec.queueInputBuffer(idx, 0, len, pts, 0);
                pts += 16666;
            } catch (IllegalStateException e) {
                Log.w(TAG, "decoder error", e);
                releaseCodecLocked();
                waitKeyframe = true;
                requestKeyframe();
            }
        }
    }

    /** Configure a decoder from the SPS/PPS carried by the first keyframe. */
    private boolean createCodec(byte[] au, int len) {
        ByteBuffer sps = null, pps = null;
        for (int i = 0; i + 3 < len; ) {
            int sc = startCode(au, i, len);
            if (sc < 0) break;
            int nal = sc + (au[sc + 2] == 1 ? 3 : 4);
            int next = startCode(au, nal, len);
            int end = next < 0 ? len : next;
            int type = au[nal] & 0x1f;
            if (type == 7 && sps == null) sps = nalWithStartCode(au, nal, end);
            if (type == 8 && pps == null) pps = nalWithStartCode(au, nal, end);
            if (next < 0) break;
            i = next;
        }
        if (sps == null || pps == null) {
            Log.w(TAG, "keyframe without SPS/PPS");
            return false;
        }
        // Some MediaTek ROMs hide their decoder from MediaCodecList; try it by name.
        String[] candidates = { hardwareDecoder(), "OMX.MTK.VIDEO.DECODER.AVC", "OMX.google.h264.decoder" };
        for (String n : candidates) {
            if (n == null) continue;
            MediaCodec c = null;
            try {
                MediaFormat fmt = MediaFormat.createVideoFormat("video/avc", streamW, streamH);
                fmt.setByteBuffer("csd-0", sps);
                fmt.setByteBuffer("csd-1", pps);
                fmt.setInteger(MediaFormat.KEY_MAX_INPUT_SIZE, Math.max(streamW * streamH * 3 / 2, 1 << 20));
                fmt.setInteger("priority", 0);          // realtime
                fmt.setInteger("vdec-lowlatency", 1);   // MediaTek: no reorder delay
                fmt.setInteger("low-latency", 1);       // Android 11+
                c = MediaCodec.createByCodecName(n);
                c.configure(fmt, surface, null, 0);
                c.start();
                codec = c;
                Log.i(TAG, "decoder " + n + " " + streamW + "x" + streamH);
                final MediaCodec mc = c;
                drainer = new Thread(new Runnable() {
                    @Override
                    public void run() { drain(mc); }
                }, "aoa-drain");
                drainer.start();
                return true;
            } catch (Exception e) {
                Log.w(TAG, "decoder " + n + " failed", e);
                if (c != null) c.release();
            }
        }
        return false;
    }

    private void drain(MediaCodec c) {
        MediaCodec.BufferInfo info = new MediaCodec.BufferInfo();
        while (running && c == codec) {
            int idx;
            try {
                idx = c.dequeueOutputBuffer(info, 100000);
            } catch (IllegalStateException e) {
                return;
            }
            if (idx >= 0) {
                c.releaseOutputBuffer(idx, true);
                if (!firstFrame) {
                    firstFrame = true;
                    listener.onFirstFrame(this);
                }
            }
        }
    }

    private void releaseCodec() {
        synchronized (codecLock) {
            releaseCodecLocked();
        }
    }

    private void releaseCodecLocked() {
        MediaCodec c = codec;
        Thread d = drainer;
        codec = null;
        drainer = null;
        waitKeyframe = true;
        if (c == null) return;
        if (d != null) {
            try { d.join(500); } catch (InterruptedException ignored) {}
        }
        try { c.stop(); } catch (Exception ignored) {}
        c.release();
    }

    private static String hardwareDecoder() {
        int n = MediaCodecList.getCodecCount();
        for (int i = 0; i < n; i++) {
            MediaCodecInfo info = MediaCodecList.getCodecInfoAt(i);
            if (info.isEncoder()) continue;
            String name = info.getName();
            boolean avc = false;
            for (String t : info.getSupportedTypes()) avc |= t.equalsIgnoreCase("video/avc");
            if (avc) Log.i(TAG, "available AVC decoder: " + name);
            if (isSoftware(name)) continue;
            for (String t : info.getSupportedTypes()) {
                if (t.equalsIgnoreCase("video/avc")) return name;
            }
        }
        return null;
    }

    static boolean isSoftware(String name) {
        return name.startsWith("OMX.google.") || name.startsWith("c2.android.") || name.contains(".sw.")
                || name.endsWith(".sw");
    }

    // -------------------------------------------------------------------- audio

    private void startAudio(int rate, int channels, int format) {
        if (format != 1 || channels < 1 || channels > 2 || rate < 8000 || rate > 192000) return;
        if (player != null && rate == audioRate && channels == audioChannels) return;
        stopAudio();
        audioRate = rate;
        audioChannels = channels;
        int chMask = channels == 2 ? AudioFormat.CHANNEL_OUT_STEREO : AudioFormat.CHANNEL_OUT_MONO;
        int min = AudioTrack.getMinBufferSize(rate, chMask, AudioFormat.ENCODING_PCM_16BIT);
        int frame = 2 * channels;
        int size = Math.max(min, rate * frame / 10); // >= 100 ms absorbs USB jitter
        final AudioTrack track;
        try {
            track = new AudioTrack(
                    new AudioAttributes.Builder()
                            .setUsage(AudioAttributes.USAGE_MEDIA)
                            .setContentType(AudioAttributes.CONTENT_TYPE_MUSIC)
                            .build(),
                    new AudioFormat.Builder()
                            .setSampleRate(rate)
                            .setChannelMask(chMask)
                            .setEncoding(AudioFormat.ENCODING_PCM_16BIT)
                            .build(),
                    size, AudioTrack.MODE_STREAM, AudioManager.AUDIO_SESSION_ID_GENERATE);
        } catch (IllegalArgumentException e) {
            Log.w(TAG, "audio output unavailable", e);
            return;
        }
        if (track.getState() != AudioTrack.STATE_INITIALIZED) {
            track.release();
            return;
        }
        audioQueue.clear();
        player = new Thread(new Runnable() {
            @Override
            public void run() { play(track); }
        }, "aoa-audio");
        player.start();
        Log.i(TAG, "audio " + rate + " Hz, " + channels + " ch");
    }

    private void play(AudioTrack track) {
        boolean playing = false;
        try {
            while (running && player == Thread.currentThread()) {
                byte[] pcm = audioQueue.poll(200, TimeUnit.MILLISECONDS);
                if (pcm == null) {
                    if (playing) {      // the PC stopped sending: let the buffer drain
                        track.pause();
                        track.flush();
                        playing = false;
                    }
                    continue;
                }
                track.write(pcm, 0, pcm.length);
                if (!playing) {
                    track.play();
                    playing = true;
                }
            }
        } catch (InterruptedException ignored) {
        } finally {
            try { track.stop(); } catch (IllegalStateException ignored) {}
            track.release();
        }
    }

    private void stopAudio() {
        Thread t = player;
        player = null;
        if (t == null) return;
        t.interrupt();
        try { t.join(500); } catch (InterruptedException ignored) {}
        audioQueue.clear();
    }

    /**
     * The f_accessory driver rejects reads larger than its 16 KiB request buffer
     * (EINVAL), so always read exactly one full chunk and serve callers from it.
     */
    private static final class AccessoryInputStream extends InputStream {
        private static final int CHUNK = 16384;
        private final InputStream in;
        private final byte[] buf = new byte[CHUNK];
        private int pos, count;

        AccessoryInputStream(InputStream in) { this.in = in; }

        private boolean fill() throws IOException {
            pos = 0;
            count = in.read(buf, 0, CHUNK);
            return count > 0;
        }

        @Override
        public int read() throws IOException {
            if (pos >= count && !fill()) return -1;
            return buf[pos++] & 0xff;
        }

        @Override
        public int read(byte[] b, int off, int len) throws IOException {
            if (len == 0) return 0;
            if (pos >= count && !fill()) return -1;
            int n = Math.min(len, count - pos);
            System.arraycopy(buf, pos, b, off, n);
            pos += n;
            return n;
        }
    }

    private static int startCode(byte[] b, int from, int len) {
        for (int i = from; i + 2 < len; i++) {
            if (b[i] == 0 && b[i + 1] == 0 && (b[i + 2] == 1 || (i + 3 < len && b[i + 2] == 0 && b[i + 3] == 1))) {
                return i;
            }
        }
        return -1;
    }

    private static ByteBuffer nalWithStartCode(byte[] b, int nal, int end) {
        while (end > nal && b[end - 1] == 0) end--; // trailing zero bytes belong to the next start code
        ByteBuffer bb = ByteBuffer.allocate(4 + end - nal);
        bb.put(new byte[] { 0, 0, 0, 1 }).put(b, nal, end - nal).flip();
        return bb;
    }

    // --------------------------------------------------------------------- I/O

    private void sendHello() {
        byte[] n = name.getBytes(Charset.forName("UTF-8"));
        int nl = Math.min(n.length, 32);
        int nm = Math.min(modes.length / 2, 255);
        byte[] d = description.getBytes(Charset.forName("UTF-8"));
        int dl = Math.min(d.length, 120);
        byte[] p = new byte[11 + nl + 2 + 4 * nm + 1 + dl];
        putShort(p, 0, PROTO_VERSION);
        putShort(p, 2, width);
        putShort(p, 4, height);
        putShort(p, 6, xdpi);
        putShort(p, 8, ydpi);
        p[10] = (byte) nl;
        System.arraycopy(n, 0, p, 11, nl);
        int o = 11 + nl;
        p[o++] = (byte) HELLO_AUDIO;
        p[o++] = (byte) nm;
        for (int i = 0; i < nm; i++, o += 4) {
            putShort(p, o, modes[2 * i]);
            putShort(p, o + 2, modes[2 * i + 1]);
        }
        p[o++] = (byte) dl;
        System.arraycopy(d, 0, p, o, dl);
        lastHello = SystemClock.uptimeMillis();
        send(MSG_HELLO, p, p.length);
    }

    private void requestKeyframe() {
        long now = SystemClock.uptimeMillis();
        if (now - lastKeyRequest < 500) return;
        lastKeyRequest = now;
        send(MSG_KEYFRAME, null, 0);
    }

    private void send(int type, byte[] payload, int len) {
        byte[] m = new byte[HDR + len];
        putInt(m, 0, MAGIC);
        m[4] = (byte) type;
        putInt(m, 8, len);
        if (len > 0) System.arraycopy(payload, 0, m, HDR, len);
        synchronized (writeLock) {
            try {
                if (out != null) out.write(m);
            } catch (IOException e) {
                Log.d(TAG, "write failed: " + e.getMessage());
            }
        }
    }

    private void closeQuietly() {
        try { pfd.close(); } catch (IOException ignored) {}
    }

    /** Read a header, sliding byte-by-byte until the magic lines up. */
    private static void readHeader(InputStream in, byte[] hdr) throws IOException {
        readFully(in, hdr, HDR);
        while (getInt(hdr, 0) != MAGIC) {
            System.arraycopy(hdr, 1, hdr, 0, HDR - 1);
            int b = in.read();
            if (b < 0) throw new EOFException();
            hdr[HDR - 1] = (byte) b;
        }
    }

    private static void readFully(InputStream in, byte[] b, int len) throws IOException {
        int off = 0;
        while (off < len) {
            int r = in.read(b, off, len - off);
            if (r < 0) throw new EOFException();
            off += r;
        }
    }

    private static int getInt(byte[] b, int o) {
        return (b[o] & 0xff) << 24 | (b[o + 1] & 0xff) << 16 | (b[o + 2] & 0xff) << 8 | (b[o + 3] & 0xff);
    }

    private static int getShort(byte[] b, int o) {
        return (b[o] & 0xff) << 8 | (b[o + 1] & 0xff);
    }

    private static void putInt(byte[] b, int o, int v) {
        b[o] = (byte) (v >>> 24);
        b[o + 1] = (byte) (v >>> 16);
        b[o + 2] = (byte) (v >>> 8);
        b[o + 3] = (byte) v;
    }

    private static void putShort(byte[] b, int o, int v) {
        b[o] = (byte) (v >>> 8);
        b[o + 1] = (byte) v;
    }
}
