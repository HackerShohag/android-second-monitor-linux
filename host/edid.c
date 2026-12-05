/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 Md. Abdullah Al Mamun <HackerShohag@outlook.com>
 */
#include "edid.h"

#include <string.h>

/* Reduced-blanking style timing at exactly 60.000 Hz. evdi ignores blanking,
 * but the refresh rate must be exact and stable: GNOME stores it in
 * monitors.xml and drops the saved layout (position, orientation, scale) if
 * it no longer matches. htotal % 20 == 0 and vtotal % 25 == 0 make
 * htotal * vtotal * 60 a whole number of 10 kHz pixel-clock units. */
static void put_dtd(uint8_t *d, int w, int h, int w_mm, int h_mm)
{
	const int hfront = 48, hsync = 32, vfront = 3, vsync = 5;
	int hblank = (w + 160 + 19) / 20 * 20 - w;
	int vblank = (h + 23 + 24) / 25 * 25 - h;
	int clk = (int)((long long)(w + hblank) * (h + vblank) * 60 / 10000);

	d[0] = clk & 0xff;
	d[1] = clk >> 8;
	d[2] = w & 0xff;
	d[3] = hblank & 0xff;
	d[4] = (w >> 8) << 4 | (hblank >> 8);
	d[5] = h & 0xff;
	d[6] = vblank & 0xff;
	d[7] = (h >> 8) << 4 | (vblank >> 8);
	d[8] = hfront;
	d[9] = hsync;
	d[10] = (vfront & 0xf) << 4 | (vsync & 0xf);
	d[11] = 0;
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

static void checksum(uint8_t *b)
{
	unsigned sum = 0;

	for (int i = 0; i < 127; i++)
		sum += b[i];
	b[127] = (uint8_t)(256 - (sum & 0xff));
}

size_t edid_build(uint8_t e[EDID_MAX_LEN], const char *name, const char *serial,
		  int w_mm, int h_mm, const struct edid_mode *modes, int n)
{
	static const uint8_t header[8] = { 0, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0 };
	/* sRGB primaries */
	static const uint8_t chroma[10] = { 0xee, 0x91, 0xa3, 0x54, 0x4c, 0x99, 0x26, 0x0f, 0x50, 0x54 };
	uint32_t sn = fnv1a(serial);
	uint16_t mfg = ('E' - '@') << 10 | ('V' - '@') << 5 | ('D' - '@'); /* "EVD", unassigned PNP id */
	char sn_text[9];
	int i, ext, m;

	if (n > EDID_MAX_MODES)
		n = EDID_MAX_MODES;
	ext = n > 2 ? (n - 2 + 5) / 6 : 0;

	memset(e, 0, EDID_MAX_LEN);
	memcpy(e, header, 8);
	e[8] = mfg >> 8;
	e[9] = mfg & 0xff;
	e[10] = 0x01; /* product code */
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
	e[35] = 0x20; /* 640x480@60, mandatory for CTA-861 sinks */
	for (i = 38; i < 54; i++)
		e[i] = 0x01; /* no standard timings */

	/* block 0: two detailed timings, product name, serial string */
	for (m = 0; m < 2; m++) {
		if (m < n)
			put_dtd(e + 54 + 18 * m, modes[m].w, modes[m].h, w_mm, h_mm);
		else
			e[54 + 18 * m + 3] = 0x10; /* dummy descriptor */
	}
	put_text(e + 90, 0xfc, name && *name ? name : "USB Display");
	for (i = 0; i < 8; i++)
		sn_text[i] = "0123456789ABCDEF"[(sn >> (28 - 4 * i)) & 0xf];
	sn_text[8] = 0;
	put_text(e + 108, 0xff, sn_text);
	e[126] = (uint8_t)ext;
	checksum(e);

	/* CTA-861 extensions with the remaining detailed timings, 6 per block;
	 * the first also carries a Video Capability Data Block */
	for (i = 0; i < ext; i++) {
		uint8_t *x = e + 128 * (i + 1);
		int off = 4;

		x[0] = 0x02;
		x[1] = 0x03;
		if (i == 0) {
			x[4] = 7 << 5 | 2; /* extended tag block, 2 bytes */
			x[5] = 0x00;       /* VCDB */
			x[6] = 0x40;       /* RGB quantization range selectable */
			off = 7;
		}
		x[2] = (uint8_t)off;
		for (int k = 0; k < 6 && m < n; k++, m++)
			put_dtd(x + off + 18 * k, modes[m].w, modes[m].h, w_mm, h_mm);
		checksum(x);
	}
	return 128 * (size_t)(ext + 1);
}

int edid_default_modes(struct edid_mode out[EDID_MAX_MODES])
{
	static const struct edid_mode def[] = {
		{ 960, 540 }, { 1920, 1080 }, { 1600, 900 }, { 1366, 768 }, { 1280, 720 },
		{ 1024, 576 }, { 854, 480 }, { 800, 450 }, { 768, 432 }, { 736, 414 }, { 640, 360 },
	};
	int n = (int)(sizeof(def) / sizeof(def[0]));

	memcpy(out, def, sizeof(def));
	return n;
}
