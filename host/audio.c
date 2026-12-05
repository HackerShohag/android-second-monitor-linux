/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 Md. Abdullah Al Mamun <HackerShohag@outlook.com>
 */
#include "audio.h"
#include "log.h"

#include <errno.h>
#include <pipewire/pipewire.h>
#include <pthread.h>
#include <spa/param/audio/format-utils.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define RING_BYTES  (AUDIO_RATE * AUDIO_FRAME / 5) /* 200 ms */
#define MAX_QUEUED  (AUDIO_RATE * AUDIO_FRAME / 10) /* keep latency <= 100 ms */
#define PERIOD      (AUDIO_RATE * AUDIO_FRAME / 100) /* 10 ms */

struct audio_sink {
	struct pw_thread_loop *loop;
	struct pw_stream *stream;

	pthread_mutex_t lock;
	pthread_cond_t cond;
	uint8_t ring[RING_BYTES];
	size_t head, fill;
};

static void ring_write(audio_sink *s, const uint8_t *p, size_t n)
{
	pthread_mutex_lock(&s->lock);
	if (n > RING_BYTES) {
		p += n - RING_BYTES;
		n = RING_BYTES;
	}
	/* the phone is not keeping up (or not reading): drop the oldest audio */
	if (s->fill + n > MAX_QUEUED) {
		size_t drop = s->fill + n - MAX_QUEUED;
		drop -= drop % AUDIO_FRAME;
		if (drop > s->fill)
			drop = s->fill;
		s->head = (s->head + drop) % RING_BYTES;
		s->fill -= drop;
	}
	for (size_t i = 0; i < n; i++)
		s->ring[(s->head + s->fill + i) % RING_BYTES] = p[i];
	s->fill += n;
	pthread_cond_signal(&s->cond);
	pthread_mutex_unlock(&s->lock);
}

static void on_process(void *data)
{
	audio_sink *s = data;
	struct pw_buffer *b = pw_stream_dequeue_buffer(s->stream);
	struct spa_data *d;

	if (!b)
		return;
	d = &b->buffer->datas[0];
	if (d->data && d->chunk->size > 0) {
		uint32_t off = d->chunk->offset % d->maxsize;
		uint32_t size = d->chunk->size;
		if (off + size > d->maxsize)
			size = d->maxsize - off;
		ring_write(s, (const uint8_t *)d->data + off, size);
	}
	pw_stream_queue_buffer(s->stream, b);
}

static void on_state(void *data, enum pw_stream_state old, enum pw_stream_state state,
		     const char *error)
{
	(void)data;
	(void)old;
	log_dbg("audio sink state: %s%s%s", pw_stream_state_as_string(state),
		error ? " " : "", error ? error : "");
}

static const struct pw_stream_events stream_events = {
	PW_VERSION_STREAM_EVENTS,
	.state_changed = on_state,
	.process = on_process,
};

audio_sink *audio_sink_new(const char *name, const char *serial)
{
	static int pw_inited;
	uint8_t pod_buf[1024];
	struct spa_pod_builder bld = SPA_POD_BUILDER_INIT(pod_buf, sizeof(pod_buf));
	const struct spa_pod *params[1];
	char node_name[128], desc[160];
	audio_sink *s;

	if (!pw_inited) {
		pw_init(NULL, NULL);
		pw_inited = 1;
	}
	s = calloc(1, sizeof(*s));
	pthread_mutex_init(&s->lock, NULL);
	pthread_cond_init(&s->cond, NULL);

	s->loop = pw_thread_loop_new("evdi-aoa-audio", NULL);
	if (!s->loop)
		goto fail;

	snprintf(node_name, sizeof(node_name), "evdi_aoa_display.%s", serial);
	/* same style as the hardware outputs: "Speakers - Ryzen HD Audio Controller" */
	snprintf(desc, sizeof(desc), "Speaker - %s", name && *name ? name : "Android phone");
	s->stream = pw_stream_new_simple(
		pw_thread_loop_get_loop(s->loop), desc,
		pw_properties_new(PW_KEY_MEDIA_TYPE, "Audio",
				  PW_KEY_MEDIA_CATEGORY, "Playback",
				  PW_KEY_MEDIA_CLASS, "Audio/Sink",
				  PW_KEY_NODE_NAME, node_name,
				  PW_KEY_NODE_DESCRIPTION, desc,
				  PW_KEY_DEVICE_ICON_NAME, "phone",
				  PW_KEY_NODE_LATENCY, "480/48000",
				  NULL),
		&stream_events, s);
	if (!s->stream)
		goto fail;

	params[0] = spa_format_audio_raw_build(&bld, SPA_PARAM_EnumFormat,
		&SPA_AUDIO_INFO_RAW_INIT(.format = SPA_AUDIO_FORMAT_S16_LE,
					 .rate = AUDIO_RATE,
					 .channels = AUDIO_CHANNELS,
					 .position = { SPA_AUDIO_CHANNEL_FL, SPA_AUDIO_CHANNEL_FR }));

	if (pw_stream_connect(s->stream, PW_DIRECTION_INPUT, PW_ID_ANY,
			      PW_STREAM_FLAG_MAP_BUFFERS | PW_STREAM_FLAG_RT_PROCESS,
			      params, 1) < 0)
		goto fail;
	if (pw_thread_loop_start(s->loop) < 0)
		goto fail;
	log_info("speaker \"%s\" added to the sound settings", desc);
	return s;

fail:
	log_info("audio disabled: PipeWire is not available");
	audio_sink_free(s);
	return NULL;
}

void audio_sink_free(audio_sink *s)
{
	if (!s)
		return;
	if (s->loop)
		pw_thread_loop_stop(s->loop);
	if (s->stream)
		pw_stream_destroy(s->stream);
	if (s->loop)
		pw_thread_loop_destroy(s->loop);
	pthread_cond_destroy(&s->cond);
	pthread_mutex_destroy(&s->lock);
	free(s);
}

size_t audio_sink_read(audio_sink *s, uint8_t *buf, size_t max, int timeout_ms)
{
	struct timespec ts;
	size_t n;

	clock_gettime(CLOCK_REALTIME, &ts);
	ts.tv_nsec += (long)timeout_ms * 1000000L;
	ts.tv_sec += ts.tv_nsec / 1000000000L;
	ts.tv_nsec %= 1000000000L;

	pthread_mutex_lock(&s->lock);
	while (s->fill < PERIOD) {
		if (pthread_cond_timedwait(&s->cond, &s->lock, &ts) == ETIMEDOUT)
			break;
	}
	n = s->fill < max ? s->fill : max;
	n -= n % AUDIO_FRAME;
	for (size_t i = 0; i < n; i++)
		buf[i] = s->ring[(s->head + i) % RING_BYTES];
	s->head = (s->head + n) % RING_BYTES;
	s->fill -= n;
	pthread_mutex_unlock(&s->lock);
	return n;
}
