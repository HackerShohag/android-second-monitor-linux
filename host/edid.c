/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 Md. Abdullah Al Mamun <HackerShohag@outlook.com>
 */
#include "edid.h"

#include <string.h>

struct timing {
	int clock_khz;
	int hactive, hfront, hsync, hback;
	int vactive, vfront, vsync, vback;
};

/* 960x540: htotal 1200 x vtotal 550 x 60 Hz = 39.6 MHz exactly. */
static const struct timing T_960x540  = { 39600,  960, 48, 32, 160,  540, 3, 5, 2 };
/* CEA-861 1280x720@60 */
static const struct timing T_1280x720 = { 74250, 1280, 110, 40, 220, 720, 5, 5, 20 };

/* Smaller and in-between 16:9 modes, all exactly 60 Hz; they go in the
 * CTA-861 extension block. */
static const struct timing T_extra[] = {
	{ 18000,  640, 16, 64,  80, 360, 3, 5,  7 }, /*  800 x 375 */
	{ 28500,  800, 24, 80,  96, 450, 3, 5, 17 }, /* 1000 x 475 */
	{ 30720,  854, 32, 48,  90, 480, 3, 5, 12 }, /* 1024 x 500 */
	{ 46080, 1024, 40, 104, 112, 576, 3, 5, 16 }, /* 1280 x 600 */
	{ 72000, 1366, 14, 56,  64, 768, 3, 5, 24 }, /* 1500 x 800 */
};

static void put_dtd(uint8_t *d, const struct timing *t, int w_mm, int h_mm)
{
	int hblank = t->hfront + t->hsync + t->hback;
	int vblank = t->vfront + t->vsync + t->vback;
	int clk = t->clock_khz / 10;

	d[0] = clk & 0xff;
	d[1] = clk >> 8;
	d[2] = t->hactive & 0xff;
	d[3] = hblank & 0xff;
	d[4] = (t->hactive >> 8) << 4 | (hblank >> 8);
	d[5] = t->vactive & 0xff;
	d[6] = vblank & 0xff;
	d[7] = (t->vactive >> 8) << 4 | (vblank >> 8);
	d[8] = t->hfront & 0xff;
	d[9] = t->hsync & 0xff;
	d[10] = (t->vfront & 0xf) << 4 | (t->vsync & 0xf);
	d[11] = (t->hfront >> 8) << 6 | (t->hsync >> 8) << 4 |
		(t->vfront >> 4) << 2 | (t->vsync >> 4);
	d[12] = w_mm & 0xff;
	d[13] = h_mm & 0xff;
	d[14] = (w_mm >> 8) << 4 | (h_mm >> 8);
	d[15] = 0;
	d[16] = 0;
	d[17] = 0x1e; /* digital separate sync, +hsync +vsync */
}

static void put_text(uint8_t *d, uint8_t tag, const char *s)
{
	size_t i, n = strlen(s);

	memset(d, 0, 5);
	d[3] = tag;
	if (n > 13)
		n = 13;
	for (i = 0; i < 13; i++)
		d[5 + i] = i < n ? (uint8_t)s[i] : (i == n ? 0x0a : 0x20);
}

static uint32_t fnv1a(const char *s)
{
	uint32_t h = 2166136261u;

	while (*s)
		h = (h ^ (uint8_t)*s++) * 16777619u;
	return h;
}

void edid_build(uint8_t e[EDID_LEN], const char *name, const char *serial,
		int w_mm, int h_mm)
{
	static const uint8_t header[8] = { 0, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0 };
	/* sRGB primaries */
	static const uint8_t chroma[10] = { 0xee, 0x91, 0xa3, 0x54, 0x4c, 0x99, 0x26, 0x0f, 0x50, 0x54 };
	uint32_t sn = fnv1a(serial);
	uint16_t mfg = ('E' - '@') << 10 | ('V' - '@') << 5 | ('D' - '@'); /* "EVD", unassigned PNP id */
	char sn_text[14];
	unsigned sum = 0;
	int i;

	memset(e, 0, EDID_LEN);
	memcpy(e, header, 8);
	e[8] = mfg >> 8;
	e[9] = mfg & 0xff;
	e[10] = 0x01; /* product code */
	e[11] = 0x00;
	e[12] = sn;
	e[13] = sn >> 8;
	e[14] = sn >> 16;
	e[15] = sn >> 24;
	e[16] = 1;    /* week */
	e[17] = 36;   /* 2026 */
	e[18] = 1;    /* EDID 1.4 */
	e[19] = 4;
	e[20] = 0x80; /* digital input */
	e[21] = (w_mm + 5) / 10;
	e[22] = (h_mm + 5) / 10;
	e[23] = 120;  /* gamma 2.2 */
	e[24] = 0x02 | 0x04; /* preferred timing is native, sRGB default colour space */
	memcpy(e + 25, chroma, 10);
	/* established timings 35..37 stay 0 */

	/* standard timings 38..53 (DMT, 16:9, 60 Hz): 1600x900, 1920x1080 */
	for (i = 38; i < 54; i += 2) {
		e[i] = 0x01;
		e[i + 1] = 0x01;
	}
	e[38] = 1600 / 8 - 31; e[39] = 0xc0;
	e[40] = 1920 / 8 - 31; e[41] = 0xc0;

	put_dtd(e + 54, &T_960x540, w_mm, h_mm);
	put_dtd(e + 72, &T_1280x720, w_mm, h_mm);
	put_text(e + 90, 0xfc, name && *name ? name : "USB Display");
	for (i = 0; i < 8; i++)
		sn_text[i] = "0123456789ABCDEF"[(sn >> (28 - 4 * i)) & 0xf];
	sn_text[8] = 0;
	put_text(e + 108, 0xff, sn_text);

	e[126] = 1; /* one CTA-861 extension */
	for (i = 0; i < 127; i++)
		sum += e[i];
	e[127] = (uint8_t)(256 - (sum & 0xff));

	/* CTA-861 extension: one Video Capability Data Block (RGB range
	 * selectable), then the extra detailed timings */
	uint8_t *x = e + 128;
	x[0] = 0x02;
	x[1] = 0x03;
	x[2] = 4 + 3;
	x[3] = 0;
	x[4] = 7 << 5 | 2; /* extended tag block, 2 bytes */
	x[5] = 0x00;       /* VCDB */
	x[6] = 0x40;       /* QS: RGB quantization range selectable */
	for (i = 0; i < (int)(sizeof(T_extra) / sizeof(T_extra[0])); i++)
		put_dtd(x + 7 + 18 * i, &T_extra[i], w_mm, h_mm);
	sum = 0;
	for (i = 0; i < 127; i++)
		sum += x[i];
	x[127] = (uint8_t)(256 - (sum & 0xff));
}
