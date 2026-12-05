/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 Md. Abdullah Al Mamun <HackerShohag@outlook.com>
 */
#ifndef AUDIO_H
#define AUDIO_H

#include <stddef.h>
#include <stdint.h>

#define AUDIO_RATE     48000
#define AUDIO_CHANNELS 2
#define AUDIO_FRAME    (AUDIO_CHANNELS * 2) /* s16le */

typedef struct audio_sink audio_sink;

/* Create a PipeWire sink ("Speaker - <name>") that shows up in the desktop's
 * sound settings. Returns NULL if PipeWire is not available. */
audio_sink *audio_sink_new(const char *name, const char *serial);
void audio_sink_free(audio_sink *s);

/* Take up to max bytes of queued PCM (whole frames), waiting up to
 * timeout_ms for at least one 10 ms period. Returns bytes copied. */
size_t audio_sink_read(audio_sink *s, uint8_t *buf, size_t max, int timeout_ms);

#endif
