/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 Md. Abdullah Al Mamun <HackerShohag@outlook.com>
 */
#include "encoder.h"
#include "log.h"

#include <gst/app/gstappsink.h>
#include <gst/app/gstappsrc.h>
#include <gst/gst.h>
#include <gst/video/video.h>
#include <stdlib.h>

struct encoder {
	GstElement *pipe;
	GstAppSrc *src;
	GstAppSink *sink;
};

struct pulled {
	GstSample *sample;
	GstMapInfo map;
	GstBuffer *buf;
};

#define FOURCC(a, b, c, d) ((uint32_t)(a) | (uint32_t)(b) << 8 | (uint32_t)(c) << 16 | (uint32_t)(d) << 24)

/* DRM fourcc (little-endian packed) -> GStreamer byte-order format name */
static const char *gst_format(uint32_t drm_format)
{
	switch (drm_format) {
	case FOURCC('X', 'B', '2', '4'):
	case FOURCC('A', 'B', '2', '4'):
		return "RGBx";
	case FOURCC('A', 'R', '3', '0'):
	case FOURCC('X', 'R', '3', '0'):
		return "BGR10A2_LE";
	case FOURCC('A', 'B', '3', '0'):
	case FOURCC('X', 'B', '3', '0'):
		return "RGB10A2_LE";
	default: /* XR24 / AR24 */
		return "BGRx";
	}
}

/* x264 unless openh264 was asked for, or x264enc is not installed (Fedora
 * only ships openh264) */
static gboolean use_openh264(const struct encoder_opts *o)
{
	GstElementFactory *x264;

	if (o->codec)
		return g_strcmp0(o->codec, "openh264") == 0;
	x264 = gst_element_factory_find("x264enc");
	if (x264) {
		gst_object_unref(x264);
		return FALSE;
	}
	log_info("x264enc not found, using openh264");
	return TRUE;
}

static char *pipeline_desc(int w, int h, uint32_t drm_format, const struct encoder_opts *o)
{
	int gop = o->fps * o->gop_seconds;
	char *enc;
	char *desc;

	if (use_openh264(o))
		enc = g_strdup_printf("openh264enc usage-type=screen complexity=low "
				      "rate-control=bitrate bitrate=%d gop-size=%d",
				      o->kbps * 1000, gop);
	else
		enc = g_strdup_printf("x264enc tune=zerolatency speed-preset=ultrafast "
				      "bitrate=%d vbv-buf-capacity=200 key-int-max=%d "
				      "byte-stream=true", o->kbps, gop);

	desc = g_strdup_printf(
		"appsrc name=src is-live=true format=time do-timestamp=true block=false "
		"max-buffers=2 leaky-type=downstream "
		"caps=video/x-raw,format=%s,width=%d,height=%d,framerate=%d/1 "
		"! videoconvert n-threads=2 ! video/x-raw,format=I420 "
		"! %s ! video/x-h264,profile=constrained-baseline "
		"! h264parse config-interval=-1 "
		"! video/x-h264,stream-format=byte-stream,alignment=au "
		"! appsink name=sink sync=false max-buffers=16 drop=false",
		gst_format(drm_format), w, h, o->fps, enc);
	g_free(enc);
	return desc;
}

encoder *encoder_new(int w, int h, uint32_t drm_format, const struct encoder_opts *o)
{
	GError *err = NULL;
	encoder *e;
	char *desc;

	if (!gst_is_initialized())
		gst_init(NULL, NULL);

	desc = pipeline_desc(w, h, drm_format, o);
	log_dbg("pipeline: %s", desc);
	e = calloc(1, sizeof(*e));
	e->pipe = gst_parse_launch(desc, &err);
	g_free(desc);
	if (!e->pipe || err) {
		log_err("cannot build encoder pipeline: %s", err ? err->message : "?");
		g_clear_error(&err);
		if (e->pipe)
			gst_object_unref(e->pipe);
		free(e);
		return NULL;
	}
	e->src = GST_APP_SRC(gst_bin_get_by_name(GST_BIN(e->pipe), "src"));
	e->sink = GST_APP_SINK(gst_bin_get_by_name(GST_BIN(e->pipe), "sink"));
	if (gst_element_set_state(e->pipe, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE) {
		log_err("encoder pipeline failed to start");
		encoder_free(e);
		return NULL;
	}
	return e;
}

void encoder_free(encoder *e)
{
	if (!e)
		return;
	gst_element_set_state(e->pipe, GST_STATE_NULL);
	if (e->src)
		gst_object_unref(e->src);
	if (e->sink)
		gst_object_unref(e->sink);
	gst_object_unref(e->pipe);
	free(e);
}

int encoder_push(encoder *e, const uint8_t *pixels, size_t size)
{
	GstBuffer *b = gst_buffer_new_memdup(pixels, size);
	return gst_app_src_push_buffer(e->src, b) == GST_FLOW_OK ? 0 : -1;
}

void encoder_force_keyframe(encoder *e)
{
	GstEvent *ev = gst_video_event_new_upstream_force_key_unit(GST_CLOCK_TIME_NONE, TRUE, 0);
	gst_element_send_event(GST_ELEMENT(e->sink), ev);
}

bool encoder_pull(encoder *e, int timeout_ms, encoded_frame *out)
{
	GstSample *s = gst_app_sink_try_pull_sample(e->sink, (GstClockTime)timeout_ms * GST_MSECOND);
	struct pulled *p;

	if (!s)
		return false;
	p = calloc(1, sizeof(*p));
	p->sample = s;
	p->buf = gst_sample_get_buffer(s);
	if (!p->buf || !gst_buffer_map(p->buf, &p->map, GST_MAP_READ)) {
		gst_sample_unref(s);
		free(p);
		return false;
	}
	out->data = p->map.data;
	out->size = p->map.size;
	out->keyframe = !GST_BUFFER_FLAG_IS_SET(p->buf, GST_BUFFER_FLAG_DELTA_UNIT);
	out->priv = p;
	return true;
}

void encoder_release(encoded_frame *f)
{
	struct pulled *p = f->priv;

	if (!p)
		return;
	gst_buffer_unmap(p->buf, &p->map);
	gst_sample_unref(p->sample);
	free(p);
	f->priv = NULL;
}
