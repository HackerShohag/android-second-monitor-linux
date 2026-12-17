/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 Md. Abdullah Al Mamun <HackerShohag@outlook.com>
 */
#ifndef ENCODER_H
#define ENCODER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct encoder encoder;

struct encoder_opts {
	const char *codec; /* "x264", "openh264", or NULL: x264 if installed, else openh264 */
	int kbps;
	int fps;
	int gop_seconds;
};

typedef struct {
	const uint8_t *data;
	size_t size;
	bool keyframe;
	void *priv;
} encoded_frame;

/* Raw input is 32 bpp, stride = width * 4. drm_format is the DRM fourcc of
 * the evdi framebuffer (XRGB8888, XBGR8888, ...). */
encoder *encoder_new(int width, int height, uint32_t drm_format,
		     const struct encoder_opts *o);
void encoder_free(encoder *e);

/* Copies the frame; drops the oldest queued raw frame if the encoder lags. */
int encoder_push(encoder *e, const uint8_t *pixels, size_t size);
void encoder_force_keyframe(encoder *e);

/* Wait up to timeout_ms for an encoded access unit. Returns false on timeout. */
bool encoder_pull(encoder *e, int timeout_ms, encoded_frame *out);
void encoder_release(encoded_frame *f);

#endif
