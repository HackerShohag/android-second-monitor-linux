/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 Md. Abdullah Al Mamun <HackerShohag@outlook.com>
 */
/* evdi-aoa-display: turn an Android phone into a native GNOME/KMS monitor.
 *
 * evdi virtual DRM connector -> grab damaged frames -> H.264 (GStreamer)
 * -> Android Open Accessory bulk pipe -> phone app (MediaCodec decoder).
 */
#define _GNU_SOURCE
#include "aoa.h"
#include "audio.h"
#include "edid.h"
#include "encoder.h"
#include "log.h"
#include "protocol.h"

#include <errno.h>
#include <evdi_lib.h>
#include <getopt.h>
#include <gst/gst.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define VERSION "1.2.7"
#define PHONES_FILE "/etc/evdi-aoa-display/phones"

#define PING_INTERVAL_MS   500
#define VIDEO_WRITE_TMO_MS 3000 /* phone stalled this long = gone */
#define CTRL_WRITE_TMO_MS  200
#define SWITCH_TIMEOUT_MS  10000
#define SETTLE_MS          1000  /* after plug-in, before the AOA request */
#define REENUM_WAIT_MS     4000  /* per AOA request, before trying again */
/* Handing the phone back to normal USB (file transfer, tethering) */
#define NO_APP_MS          15000 /* no answer from the app, the first time a
				    phone is switched on this PC (setup:
				    Android asks "Open USB Display?")        */
#define KNOWN_APP_MS       4000  /* same, later: an app set to open for the
				    accessory answers in about a second     */
#define STALL_MS           10000 /* app stopped reading video                */
#define LEFT_MS            1500  /* app closed by the user, not reopened      */
#define SELF_EXIT_MS       2500  /* gone and back in normal mode this fast:
				    the USB mode was changed on the phone   */
#define UNPLUG_MS          3000  /* absent this long = unplugged             */

int g_verbose;
static volatile sig_atomic_t g_quit;

struct hello {
	int version, width, height, xdpi, ydpi;
	char name[64];
	char desc[128]; /* readable phone name, may be empty */
	int flags, n_modes;
	struct edid_mode modes[EDID_MAX_MODES];
};

enum state { WAIT_HELLO, STREAMING };

struct app {
	/* options */
	const char *serial;
	struct encoder_opts eo;
	bool test_pattern;
	int wait_s, grace_s;

	libusb_context *usb;
	char serial_found[128];

	/* session */
	aoa_dev dev;
	pthread_t reader_th, sender_th;
	atomic_bool threads_stop, dev_gone, stalled, got_bye, want_key;
	atomic_int bye_reason;
	atomic_int hello_seq;
	atomic_bool waiting; /* reported to the phone in PING flags */
	pthread_mutex_t hello_lock;
	struct hello hello;

	pthread_mutex_t write_lock;
	atomic_ullong last_write_ms;
	uint8_t *txbuf;
	size_t txcap;

	/* encoder (replaced only by the main thread, under enc_lock) */
	pthread_mutex_t enc_lock;
	encoder *enc;

	/* phone speaker */
	audio_sink *sink;
	pthread_t audio_th;
	atomic_bool audio_stop, audio_resend;

	/* display source */
	evdi_handle evdi;
	int evdi_index;
	bool evdi_connected, buf_registered, update_requested;
	bool mode_dirty, update_ready;
	struct evdi_mode pending_mode;
	int w, h;
	uint32_t fmt;
	uint8_t *fb;
	uint64_t last_grab_ms;
	unsigned frame_no;
};

static uint64_t now_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void sleep_ms(int ms)
{
	struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L };
	nanosleep(&ts, NULL);
}

/* ------------------------------------------------------------------ USB I/O */

static int send_msg(struct app *a, uint8_t type, uint8_t flags, const uint8_t *payload,
		    size_t len, unsigned timeout_ms)
{
	int r;

	pthread_mutex_lock(&a->write_lock);
	if (a->txcap < PROTO_HDR_LEN + len) {
		a->txcap = (PROTO_HDR_LEN + len) * 3 / 2;
		a->txbuf = realloc(a->txbuf, a->txcap);
	}
	proto_header(a->txbuf, type, flags, (uint32_t)len);
	if (len)
		memcpy(a->txbuf + PROTO_HDR_LEN, payload, len);
	r = aoa_write(&a->dev, a->txbuf, PROTO_HDR_LEN + len, timeout_ms);
	if (r == 0)
		a->last_write_ms = now_ms();
	pthread_mutex_unlock(&a->write_lock);

	if (usb_error_is_fatal(r))
		a->dev_gone = true;
	return r;
}

static void handle_message(struct app *a, uint8_t type, const uint8_t *p, uint32_t len)
{
	switch (type) {
	case MSG_HELLO: {
		struct hello h = { 0 };
		if (len < 11)
			return;
		h.version = proto_get_u16(p);
		h.width = proto_get_u16(p + 2);
		h.height = proto_get_u16(p + 4);
		h.xdpi = proto_get_u16(p + 6);
		h.ydpi = proto_get_u16(p + 8);
		size_t n = p[10];
		if (n > len - 11)
			n = len - 11;
		if (n >= sizeof(h.name))
			n = sizeof(h.name) - 1;
		memcpy(h.name, p + 11, n);
		/* v2: capabilities and the modes the phone can decode */
		const uint8_t *q = p + 11 + p[10];
		const uint8_t *end = p + len;
		if (h.version >= 2 && q + 2 <= end) {
			int cnt = q[1];
			h.flags = q[0];
			q += 2;
			for (int i = 0; i < cnt && q + 4 <= end; i++, q += 4) {
				int w = proto_get_u16(q) & ~1, ht = proto_get_u16(q + 2) & ~1;
				bool dup = false;
				if (w < 320 || ht < 200 || w > 4094 || ht > 4094)
					continue;
				for (int k = 0; k < h.n_modes; k++)
					dup |= h.modes[k].w == w && h.modes[k].h == ht;
				if (!dup && h.n_modes < EDID_MAX_MODES)
					h.modes[h.n_modes++] = (struct edid_mode){ w, ht };
			}
			if (q < end) {
				size_t dl = q[0];
				if (dl > (size_t)(end - q - 1))
					dl = end - q - 1;
				if (dl >= sizeof(h.desc))
					dl = sizeof(h.desc) - 1;
				memcpy(h.desc, q + 1, dl);
			}
		}
		pthread_mutex_lock(&a->hello_lock);
		a->hello = h;
		pthread_mutex_unlock(&a->hello_lock);
		a->got_bye = false;
		a->hello_seq++;
		log_info("phone app ready: %s %dx%d (%d dpi, protocol v%d, %d modes%s)", h.name,
			 h.width, h.height, h.xdpi, h.version, h.n_modes,
			 h.flags & HELLO_AUDIO ? ", speaker" : "");
		break;
	}
	case MSG_KEYFRAME:
		log_dbg("phone requested a keyframe");
		a->want_key = true;
		break;
	case MSG_BYE:
		a->bye_reason = len >= 1 && p[0] == BYE_LEFT ? BYE_LEFT : BYE_PAUSED;
		log_info("%s", a->bye_reason == BYE_LEFT ? "phone app closed"
							  : "phone app paused (screen off)");
		a->got_bye = true;
		break;
	default:
		log_dbg("ignoring message type 0x%02x", type);
	}
}

static void *reader_main(void *arg)
{
	struct app *a = arg;
	uint8_t acc[16384 + PROTO_MAX_CTRL + PROTO_HDR_LEN];
	size_t fill = 0;

	while (!a->threads_stop) {
		int got = 0;
		int r = aoa_read(&a->dev, acc + fill, 16384, &got, 200);

		if (r == LIBUSB_ERROR_TIMEOUT && got == 0)
			continue;
		if (r != 0 && r != LIBUSB_ERROR_TIMEOUT) {
			if (r == LIBUSB_ERROR_PIPE) {
				libusb_clear_halt(a->dev.h, a->dev.ep_in);
				continue;
			}
			log_dbg("accessory read: %s", libusb_strerror(r));
			if (usb_error_is_fatal(r)) {
				a->dev_gone = true;
				break;
			}
			sleep_ms(50);
			continue;
		}
		fill += got;
		while (fill >= PROTO_HDR_LEN) {
			uint32_t len;

			if (proto_get_u32(acc) != PROTO_MAGIC) {
				memmove(acc, acc + 1, --fill); /* resync */
				continue;
			}
			len = proto_get_u32(acc + 8);
			if (len > PROTO_MAX_CTRL) {
				memmove(acc, acc + 1, --fill);
				continue;
			}
			if (fill < PROTO_HDR_LEN + len)
				break;
			handle_message(a, acc[4], acc + PROTO_HDR_LEN, len);
			fill -= PROTO_HDR_LEN + len;
			memmove(acc, acc + PROTO_HDR_LEN + len, fill);
		}
	}
	return NULL;
}

static void *sender_main(void *arg)
{
	struct app *a = arg;

	while (!a->threads_stop && !a->dev_gone) {
		encoded_frame f;
		bool got = false;

		pthread_mutex_lock(&a->enc_lock);
		if (a->enc && (got = encoder_pull(a->enc, 50, &f))) {
			int r = send_msg(a, MSG_VIDEO, f.keyframe ? FLAG_KEYFRAME : 0, f.data,
					 f.size, VIDEO_WRITE_TMO_MS);
			if (r == LIBUSB_ERROR_TIMEOUT) {
				log_info("phone stopped reading video (stalled)");
				a->stalled = true;
			}
			encoder_release(&f);
		}
		pthread_mutex_unlock(&a->enc_lock);

		if (!got) {
			if (!a->enc)
				sleep_ms(50);
			if (now_ms() - a->last_write_ms >= PING_INTERVAL_MS) {
				/* flag 1 = host waits for HELLO; times out harmlessly while
				 * the app is not reading */
				send_msg(a, MSG_PING, a->waiting ? 1 : 0, NULL, 0, CTRL_WRITE_TMO_MS);
				if (now_ms() - a->last_write_ms >= PING_INTERVAL_MS)
					a->last_write_ms = now_ms() - PING_INTERVAL_MS / 2;
			}
		}
	}
	return NULL;
}

/* ------------------------------------------------------------------- evdi */

/* Position of this phone in the enrollment list written by install.sh, or -1.
 * Each phone always takes the same evdi output, so its connector name stays
 * the same and the desktop restores its saved layout (orientation, mode). */
static int phone_slot(const char *serial)
{
	char line[256];
	int i = 0, slot = -1;
	FILE *f;

	if (!serial || !(f = fopen(PHONES_FILE, "r")))
		return -1;
	while (slot < 0 && fgets(line, sizeof(line), f)) {
		line[strcspn(line, " \t\r\n#")] = 0;
		if (!*line)
			continue;
		if (strcmp(line, serial) == 0)
			slot = i;
		i++;
	}
	fclose(f);
	return slot;
}

static bool evdi_try(struct app *a, int i)
{
	/* libevdi opens the card and drops DRM master so the compositor
	 * can take it; never open the card node ourselves first (that
	 * would make us master and GNOME could not reopen it). */
	a->evdi = evdi_open(i);
	if (a->evdi == EVDI_INVALID_HANDLE)
		return false;
	/* one daemon per evdi card, even across processes */
	if (flock(evdi_get_event_ready(a->evdi), LOCK_EX | LOCK_NB) != 0) {
		evdi_close(a->evdi);
		a->evdi = EVDI_INVALID_HANDLE;
		return false;
	}
	a->evdi_index = i;
	log_info("using evdi device /dev/dri/card%d", i);
	return true;
}

static int evdi_acquire(struct app *a)
{
	int cards[64], n = 0, slot = phone_slot(a->serial);

	for (int i = 0; i < 64; i++)
		if (evdi_check_device(i) == AVAILABLE)
			cards[n++] = i;
	if (slot >= 0 && slot < n && evdi_try(a, cards[slot]))
		return 0;
	if (slot >= n)
		log_info("only %d evdi outputs for phone slot %d; run install.sh again", n, slot);
	for (int k = 0; k < n; k++) {
		if (k == slot)
			continue;
		if (evdi_try(a, cards[k]))
			return 0;
	}
	log_err("no free evdi device. Is the module loaded? "
		"(modprobe evdi initial_device_count=1)");
	return -1;
}

static void evdi_release(struct app *a)
{
	if (a->evdi == EVDI_INVALID_HANDLE)
		return;
	evdi_close(a->evdi);
	a->evdi = EVDI_INVALID_HANDLE;
}

static void ev_mode_changed(struct evdi_mode m, void *ud)
{
	struct app *a = ud;

	log_info("GNOME set mode %dx%d@%dHz (format %.4s)", m.width, m.height,
		 m.refresh_rate, (const char *)&m.pixel_format);
	a->pending_mode = m;
	a->mode_dirty = true;
}

static void ev_update_ready(int buf, void *ud)
{
	(void)buf;
	((struct app *)ud)->update_ready = true;
}

static void ev_dpms(int mode, void *ud)
{
	(void)ud;
	log_dbg("dpms %d", mode);
}

static void ev_crtc(int state, void *ud)
{
	(void)ud;
	log_dbg("crtc state %d", state);
}

/* --------------------------------------------------------------- streaming */

static void encoder_replace(struct app *a, encoder *e)
{
	pthread_mutex_lock(&a->enc_lock);
	encoder_free(a->enc);
	a->enc = e;
	pthread_mutex_unlock(&a->enc_lock);
}

/* (Re)start the encoder at the current size and announce it to the phone. */
static int stream_start(struct app *a)
{
	uint8_t cfg[8];
	encoder *e;

	encoder_replace(a, NULL);
	e = encoder_new(a->w, a->h, a->fmt, &a->eo);
	if (!e)
		return -1;
	proto_put_u16(cfg, a->w);
	proto_put_u16(cfg + 2, a->h);
	proto_put_u16(cfg + 4, a->eo.fps);
	proto_put_u16(cfg + 6, 0);
	send_msg(a, MSG_CONFIG, 0, cfg, sizeof(cfg), 1000);
	encoder_replace(a, e);
	log_info("streaming %dx%d H.264 @ %d kbit/s", a->w, a->h, a->eo.kbps);
	/* first frame: push what we have so the phone shows something at once */
	encoder_push(a->enc, a->fb, (size_t)a->w * a->h * 4);
	return 0;
}

static void apply_mode(struct app *a)
{
	struct evdi_mode m = a->pending_mode;

	a->mode_dirty = false;
	if (m.bits_per_pixel != 32)
		log_info("warning: unexpected %d bpp mode", m.bits_per_pixel);
	if (a->buf_registered) {
		evdi_unregister_buffer(a->evdi, 0);
		a->buf_registered = false;
	}
	a->w = m.width;
	a->h = m.height;
	a->fmt = m.pixel_format;
	free(a->fb);
	a->fb = calloc((size_t)a->w * a->h, 4);
	struct evdi_buffer b = {
		.id = 0, .buffer = a->fb, .width = a->w, .height = a->h,
		.stride = a->w * 4, .rects = NULL, .rect_count = 0,
	};
	evdi_register_buffer(a->evdi, b);
	a->buf_registered = true;
	a->update_requested = false;
	a->update_ready = false;
	stream_start(a);
}

static void grab_and_push(struct app *a, bool force)
{
	struct evdi_rect rects[16];
	int n = 0;

	evdi_grab_pixels(a->evdi, rects, &n);
	a->last_grab_ms = now_ms();
	if ((n > 0 || force) && a->enc)
		encoder_push(a->enc, a->fb, (size_t)a->w * a->h * 4);
}

static void draw_test_pattern(struct app *a)
{
	uint32_t *px = (uint32_t *)a->fb;
	int bar = (int)(a->frame_no * 8 % (unsigned)a->w);

	for (int y = 0; y < a->h; y++)
		for (int x = 0; x < a->w; x++) {
			uint32_t r = x * 255 / a->w, g = y * 255 / a->h, b = 128;
			if (x >= bar && x < bar + 40)
				r = g = b = 255;
			px[y * a->w + x] = r << 16 | g << 8 | b;
		}
	a->frame_no++;
}

/* ------------------------------------------------------------------- audio */

static void *audio_main(void *arg)
{
	struct app *a = arg;
	uint8_t buf[AUDIO_RATE * AUDIO_FRAME / 50]; /* 20 ms */

	while (!a->audio_stop && !a->dev_gone) {
		if (a->audio_resend) {
			uint8_t cfg[6];
			a->audio_resend = false;
			proto_put_u32(cfg, AUDIO_RATE);
			cfg[4] = AUDIO_CHANNELS;
			cfg[5] = 1; /* s16le */
			send_msg(a, MSG_AUDIO_CONFIG, 0, cfg, sizeof(cfg), CTRL_WRITE_TMO_MS);
		}
		size_t n = audio_sink_read(a->sink, buf, sizeof(buf), 50);
		if (n)
			send_msg(a, MSG_AUDIO, 0, buf, n, CTRL_WRITE_TMO_MS);
	}
	return NULL;
}

static void audio_start(struct app *a, const struct hello *h)
{
	if (a->sink || !(h->flags & HELLO_AUDIO))
		return;
	a->sink = audio_sink_new(h->desc[0] ? h->desc : h->name, a->serial_found);
	if (!a->sink)
		return;
	a->audio_stop = false;
	a->audio_resend = true;
	pthread_create(&a->audio_th, NULL, audio_main, a);
}

static void audio_stop(struct app *a)
{
	if (!a->sink)
		return;
	a->audio_stop = true;
	pthread_join(a->audio_th, NULL);
	audio_sink_free(a->sink);
	a->sink = NULL;
	log_info("speaker removed");
}

/* Monitor name for the EDID (max 13 chars): screen size and codename, e.g.
 * 6.5" lancelot. GNOME shows it as "EVD 6.5" lancelot". */
static void monitor_name(char *out, size_t len, const struct hello *h)
{
	double in = 0;

	if (h->xdpi > 0 && h->ydpi > 0) {
		double wi = (double)h->width / h->xdpi, hi = (double)h->height / h->ydpi;
		in = sqrt(wi * wi + hi * hi);
	}
	if (in < 2 || in > 30) { /* unknown or implausible dpi */
		snprintf(out, len, "%s", h->name);
		return;
	}
	if (fabs(in - round(in)) < 0.05 ||
	    snprintf(out, len, "%.1f\" %.40s", in, h->name) > 13)
		snprintf(out, len, "%d\" %.40s", (int)lround(in), h->name);
}

static int display_connect(struct app *a)
{
	struct hello h;
	uint8_t edid[EDID_MAX_LEN];
	struct edid_mode modes[EDID_MAX_MODES];
	int n, w_mm = 0, h_mm = 0;
	long max_area = 0;
	size_t len;

	pthread_mutex_lock(&a->hello_lock);
	h = a->hello;
	pthread_mutex_unlock(&a->hello_lock);

	if (a->test_pattern) {
		a->w = 960;
		a->h = 540;
		free(a->fb);
		a->fb = calloc((size_t)a->w * a->h, 4);
		draw_test_pattern(a);
		audio_start(a, &h);
		return stream_start(a);
	}
	/* Report 16 x 9 cm, the EDID placeholder for "size unknown, aspect
	 * 16:9" that mutter recognises. Two effects:
	 *  - from a phone's real ~400 dpi GNOME would default to 250% scale,
	 *    too much for every lower resolution ("Changes cannot be applied");
	 *    at the default 100% all modes work, and 200% is one click away;
	 *  - the monitor is then named "<vendor> <product>" (EVD lancelot)
	 *    instead of "<vendor> <size>", so several phones are told apart. */
	w_mm = 160;
	h_mm = 90;
	(void)h.xdpi;
	if (h.n_modes > 0) {
		n = h.n_modes;
		memcpy(modes, h.modes, sizeof(modes[0]) * n);
	} else {
		n = edid_default_modes(modes);
	}
	for (int i = 0; i < n; i++)
		if ((long)modes[i].w * modes[i].h > max_area)
			max_area = (long)modes[i].w * modes[i].h;
	char name[64];
	monitor_name(name, sizeof(name), &h);
	len = edid_build(edid, name, a->serial_found, w_mm, h_mm, modes, n);
	evdi_connect2(a->evdi, edid, (unsigned)len, (uint32_t)max_area,
		      (uint32_t)(max_area * 60));
	a->evdi_connected = true;
	log_info("monitor \"EVD %.13s\" connected (%d modes, preferred %dx%d)", name, n,
		 modes[0].w, modes[0].h);
	audio_start(a, &h);
	return 0;
}

static void display_disconnect(struct app *a)
{
	audio_stop(a);
	encoder_replace(a, NULL);
	if (a->evdi_connected) {
		if (a->buf_registered)
			evdi_unregister_buffer(a->evdi, 0);
		evdi_disconnect(a->evdi);
		a->evdi_connected = false;
		log_info("monitor disconnected");
	}
	a->buf_registered = false;
	a->update_requested = false;
	a->update_ready = false;
	a->w = a->h = 0;
}

/* One step of the capture loop while streaming; waits at most ~50 ms. */
static void capture_step(struct app *a)
{
	int interval = 1000 / a->eo.fps;
	uint64_t now = now_ms();

	if (a->test_pattern) {
		int wait = interval - (int)(now - a->last_grab_ms);
		if (wait > 0)
			sleep_ms(wait);
		draw_test_pattern(a);
		a->last_grab_ms = now_ms();
		if (a->enc)
			encoder_push(a->enc, a->fb, (size_t)a->w * a->h * 4);
		return;
	}

	if (a->mode_dirty)
		apply_mode(a);

	int timeout = 50;
	if (a->buf_registered && !a->update_requested) {
		int wait = interval - (int)(now - a->last_grab_ms);
		if (wait <= 0) {
			if (evdi_request_update(a->evdi, 0))
				grab_and_push(a, false);
			else
				a->update_requested = true;
		} else {
			timeout = wait;
		}
	}

	struct pollfd pfd = { .fd = evdi_get_event_ready(a->evdi), .events = POLLIN };
	if (poll(&pfd, 1, timeout) > 0) {
		struct evdi_event_context ctx = {
			.dpms_handler = ev_dpms,
			.mode_changed_handler = ev_mode_changed,
			.update_ready_handler = ev_update_ready,
			.crtc_state_handler = ev_crtc,
			.user_data = a,
		};
		evdi_handle_events(a->evdi, &ctx);
	}
	if (a->update_ready) {
		a->update_ready = false;
		a->update_requested = false;
		if (a->buf_registered)
			grab_and_push(a, false);
	}
}

/* ------------------------------------------------------------------ session */

/* Phones switched before on this PC, whether the app answered or not:
 * ~/.local/state/evdi-aoa-display/known/SERIAL. Only the first switch of a
 * phone gets the long wait for the app. */
static bool known_path(const struct app *a, char *path, size_t n)
{
	const char *base = getenv("XDG_STATE_HOME"), *home = getenv("HOME");
	char serial[sizeof(a->serial_found)];
	size_t i;

	for (i = 0; a->serial_found[i] && i < sizeof(serial) - 1; i++) {
		char c = a->serial_found[i];
		bool ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') ||
			  (c >= 'A' && c <= 'Z') || c == '-' || c == '_' || c == '.';
		serial[i] = ok ? c : '_';
	}
	serial[i] = 0;
	if (!i || serial[0] == '.')
		return false;
	if (base && base[0] == '/')
		snprintf(path, n, "%s/evdi-aoa-display/known/%s", base, serial);
	else if (home && home[0] == '/')
		snprintf(path, n, "%s/.local/state/evdi-aoa-display/known/%s", home, serial);
	else
		return false;
	return true;
}

static bool phone_known(const struct app *a)
{
	char path[512];
	return known_path(a, path, sizeof(path)) && access(path, F_OK) == 0;
}

static void phone_mark_known(const struct app *a)
{
	char path[512];
	FILE *f;

	if (!known_path(a, path, sizeof(path)) || access(path, F_OK) == 0)
		return;
	/* create each missing directory of path */
	for (char *q = strchr(path + 1, '/'); q; q = strchr(q + 1, '/')) {
		*q = 0;
		mkdir(path, 0755);
		*q = '/';
	}
	if ((f = fopen(path, "w")))
		fclose(f);
}

enum session_end {
	END_CLOSED,   /* quit, or could not open the accessory */
	END_GONE,     /* the phone left accessory mode by itself, or was unplugged */
	END_NUDGED,   /* we reset it so Android re-announces the accessory */
	END_RELEASED, /* we handed it back to normal USB */
};

/* A port reset makes Android leave accessory mode and bring back the USB
 * functions the user picked (MTP, tethering, ...). No root needed. */
static void usb_reset(struct app *a)
{
	pthread_mutex_lock(&a->write_lock);
	libusb_reset_device(a->dev.h);
	pthread_mutex_unlock(&a->write_lock);
	a->dev_gone = true;
}

static enum session_end run_session(struct app *a, libusb_device *dev, bool fresh)
{
	enum state st = WAIT_HELLO;
	enum session_end end = END_CLOSED;
	int seen_hello;
	uint64_t wait_since, release_at;
	bool nudged = fresh; /* only nudge a phone we did not just switch */
	bool talked = false; /* the app answered in this session */

	if (aoa_open(dev, &a->dev) != 0) {
		/* still re-enumerating, or claimed by another instance: retry,
		 * but not in a busy loop */
		sleep_ms(500);
		return END_CLOSED;
	}
	log_info("accessory link up (serial %s)", a->serial_found);

	a->threads_stop = a->dev_gone = a->stalled = a->got_bye = a->want_key = false;
	a->waiting = true;
	a->last_write_ms = 0;
	seen_hello = a->hello_seq;
	pthread_create(&a->reader_th, NULL, reader_main, a);
	pthread_create(&a->sender_th, NULL, sender_main, a);
	wait_since = now_ms();
	/* 0 = wait for the app forever */
	release_at = wait_since + (phone_known(a) ? KNOWN_APP_MS : NO_APP_MS);

	while (!g_quit && !a->dev_gone) {
		if (a->got_bye || a->stalled) {
			bool left = a->got_bye && a->bye_reason == BYE_LEFT;
			if (st == STREAMING)
				display_disconnect(a);
			st = WAIT_HELLO;
			a->waiting = true;
			wait_since = now_ms();
			/* screen off: keep the link, the app comes back when the
			 * screen does. Closed, or stalled: give the phone back. */
			release_at = left ? wait_since + LEFT_MS
				   : a->stalled ? wait_since + STALL_MS : 0;
			a->stalled = a->got_bye = false;
			nudged = true; /* the app exists; let the user reopen it */
			continue;
		}
		if (st == WAIT_HELLO) {
			if (a->hello_seq != seen_hello) {
				seen_hello = a->hello_seq;
				if (!talked)
					phone_mark_known(a);
				talked = true;
				if (display_connect(a) == 0) {
					st = STREAMING;
					a->waiting = false;
				}
				continue;
			}
			/* Phone was already in accessory mode but the app is not
			 * talking: a port reset makes Android re-announce the
			 * accessory, which relaunches the app. Done at most once. */
			if (!nudged && now_ms() - wait_since > 3000) {
				nudged = true;
				log_info("phone app not running, re-announcing accessory");
				usb_reset(a);
				end = END_NUDGED;
				continue;
			}
			if (release_at && now_ms() > release_at) {
				phone_mark_known(a);
				if (!talked)
					log_info("no answer from the USB Display app on phone %s (not "
						 "installed, or its prompt not accepted)", a->serial_found);
				log_info("handing phone %s back to normal USB (file transfer, "
					 "tethering); unplug and replug it to use it as a display",
					 a->serial_found);
				usb_reset(a);
				end = END_RELEASED;
				continue;
			}
			sleep_ms(50);
			continue;
		}

		/* STREAMING */
		if (a->hello_seq != seen_hello) {
			/* app restarted without saying goodbye: fresh stream */
			seen_hello = a->hello_seq;
			if (a->w > 0)
				stream_start(a);
			a->audio_resend = true;
			continue;
		}
		if (a->want_key) {
			a->want_key = false;
			if (a->enc) {
				encoder_force_keyframe(a->enc);
				encoder_push(a->enc, a->fb, (size_t)a->w * a->h * 4);
			}
		}
		capture_step(a);
	}

	if (g_quit && !a->dev_gone)
		send_msg(a, MSG_GOODBYE, 0, NULL, 0, CTRL_WRITE_TMO_MS);
	a->threads_stop = true;
	pthread_join(a->sender_th, NULL);
	pthread_join(a->reader_th, NULL);
	display_disconnect(a);
	aoa_close(&a->dev);
	if (end == END_CLOSED && a->dev_gone) {
		end = END_GONE;
		log_info("phone left accessory mode");
	} else if (end == END_CLOSED) {
		log_info("session closed");
	}
	return end;
}

/* --------------------------------------------------------------------- main */

static void on_signal(int s)
{
	(void)s;
	g_quit = 1;
}

static void usage(void)
{
	printf("Usage: evdi-aoa-display [options]\n"
	       "Use an Android phone, connected over USB, as a native external monitor.\n\n"
	       "  -s, --serial SERIAL   USB serial of the phone (default: the only Android\n"
	       "                        device connected)\n"
	       "  -b, --bitrate KBPS    H.264 bitrate (default 8000)\n"
	       "  -f, --fps N           max frame rate (default 60)\n"
	       "  -e, --encoder NAME    x264 or openh264 (default: x264 if installed,\n"
	       "                        else openh264)\n"
	       "  -w, --wait SECONDS    how long to wait for the phone to appear (default 15)\n"
	       "  -t, --test-pattern    stream a test pattern instead of an evdi monitor\n"
	       "  -v, --verbose         debug logging\n"
	       "  -V, --version\n");
}

int main(int argc, char **argv)
{
	static const struct option opts[] = {
		{ "serial", required_argument, 0, 's' },
		{ "bitrate", required_argument, 0, 'b' },
		{ "fps", required_argument, 0, 'f' },
		{ "encoder", required_argument, 0, 'e' },
		{ "wait", required_argument, 0, 'w' },
		{ "test-pattern", no_argument, 0, 't' },
		{ "verbose", no_argument, 0, 'v' },
		{ "version", no_argument, 0, 'V' },
		{ "help", no_argument, 0, 'h' },
		{ 0 },
	};
	struct app a = {
		.eo = { .codec = NULL, .kbps = 8000, .fps = 60, .gop_seconds = 5 },
		.wait_s = 15,
		.grace_s = 5,
		.evdi = EVDI_INVALID_HANDLE,
	};
	struct sigaction sa = { .sa_handler = on_signal };
	int c, switches = 0, busy = 0, rc = 0;
	bool fresh = false, gave_up = false;
	/* hold: leave the phone in normal USB mode until it is unplugged */
	bool hold = false;
	uint64_t seen_normal_ms = 0, next_switch_ms = 0, absent_since = 0, left_ms = 0;
	uint64_t deadline;

	while ((c = getopt_long(argc, argv, "s:b:f:e:w:tvVh", opts, NULL)) != -1) {
		switch (c) {
		case 's': a.serial = optarg; break;
		case 'b': a.eo.kbps = atoi(optarg); break;
		case 'f': a.eo.fps = atoi(optarg); break;
		case 'e': a.eo.codec = optarg; break;
		case 'w': a.wait_s = atoi(optarg); break;
		case 't': a.test_pattern = true; break;
		case 'v': g_verbose = 1; break;
		case 'V': printf("evdi-aoa-display " VERSION "\n"); return 0;
		case 'h': usage(); return 0;
		default: usage(); return 2;
		}
	}
	if (a.eo.fps < 1 || a.eo.fps > 120 || a.eo.kbps < 100) {
		log_err("invalid --fps or --bitrate");
		return 2;
	}

	sigaction(SIGINT, &sa, NULL);
	sigaction(SIGTERM, &sa, NULL);
	signal(SIGPIPE, SIG_IGN);
	setvbuf(stderr, NULL, _IOLBF, 0);
	gst_init(&argc, &argv);
	pthread_mutex_init(&a.hello_lock, NULL);
	pthread_mutex_init(&a.write_lock, NULL);
	pthread_mutex_init(&a.enc_lock, NULL);

	if (libusb_init(&a.usb) != 0) {
		log_err("libusb init failed");
		return 1;
	}
	if (!a.test_pattern && evdi_acquire(&a) != 0) {
		libusb_exit(a.usb);
		return 1;
	}

	deadline = now_ms() + (uint64_t)a.wait_s * 1000;
	while (!g_quit) {
		libusb_device *dev;
		enum usb_find_result fr = usb_find(a.usb, a.serial, &dev, a.serial_found,
						   sizeof(a.serial_found));

		if (fr == FIND_AMBIGUOUS) {
			log_err("several Android devices connected; pick one with --serial");
			rc = 2;
			break;
		}
		if (fr == FIND_NONE) {
			uint64_t now = now_ms();

			if (!absent_since)
				absent_since = now;
			/* a reset or a USB mode change re-enumerates the phone within
			 * about a second; gone for longer means unplugged, and the
			 * next plug-in starts over */
			if ((gave_up || hold) && now - absent_since >= UNPLUG_MS) {
				gave_up = hold = false;
				switches = busy = 0;
				seen_normal_ms = next_switch_ms = 0;
			}
			if (now > deadline) {
				log_info("phone %s not present, exiting", a.serial ? a.serial : "");
				break;
			}
			sleep_ms(250);
			continue;
		}
		absent_since = 0;
		if (fr == FIND_NORMAL) {
			uint64_t now = now_ms();

			/* back in normal mode right after leaving accessory mode on
			 * its own: the user picked File transfer, tethering, ... in
			 * the phone's USB settings. Respect that. */
			if (left_ms && now - left_ms < SELF_EXIT_MS && !hold) {
				log_info("phone %s switched to another USB mode; leaving it alone "
					 "until it is unplugged", a.serial_found);
				hold = true;
			}
			left_ms = 0;
			if (hold) {
				deadline = now + (uint64_t)a.grace_s * 1000;
				libusb_unref_device(dev);
				sleep_ms(500);
				continue;
			}
			if (!seen_normal_ms)
				seen_normal_ms = now;
			deadline = now + SWITCH_TIMEOUT_MS;
			/* let Android finish configuring USB after plug-in, and give
			 * it time to re-enumerate after each request: re-sending too
			 * early restarts its switch */
			if (now - seen_normal_ms < SETTLE_MS || now < next_switch_ms) {
				libusb_unref_device(dev);
				sleep_ms(250);
				continue;
			}
			if (switches >= 3) {
				if (!gave_up)
					log_err("phone %s does not enter accessory mode; unplug and "
						"replug it (the phone app may be stuck)", a.serial_found);
				gave_up = true;
				/* stay quiet until it is unplugged, then exit cleanly */
				deadline = now + (uint64_t)a.grace_s * 1000;
				libusb_unref_device(dev);
				sleep_ms(1000);
				continue;
			}
			log_info("switching phone %s to accessory mode", a.serial_found);
			int r = aoa_switch(dev);
			libusb_unref_device(dev);
			/* a phone that times out is busy, not unwilling: retry for ~30 s */
			if (r == LIBUSB_ERROR_TIMEOUT && ++busy <= 15) {
				next_switch_ms = now_ms() + 1000;
				continue;
			}
			switches++;
			next_switch_ms = now + REENUM_WAIT_MS;
			fresh = true;
			continue;
		}

		left_ms = 0;
		if (hold) {
			/* still in accessory mode after we handed it back (the reset
			 * did not take): wait, without talking to it */
			deadline = now_ms() + (uint64_t)a.grace_s * 1000;
			libusb_unref_device(dev);
			sleep_ms(500);
			continue;
		}
		switches = busy = 0;
		gave_up = false;
		seen_normal_ms = next_switch_ms = 0;
		enum session_end end = run_session(&a, dev, fresh);
		libusb_unref_device(dev);
		fresh = end == END_NUDGED;
		if (end == END_RELEASED)
			hold = true;
		else if (end == END_GONE)
			left_ms = now_ms();
		deadline = now_ms() + (uint64_t)a.grace_s * 1000;
	}

	evdi_release(&a);
	libusb_exit(a.usb);
	free(a.fb);
	free(a.txbuf);
	return rc;
}
