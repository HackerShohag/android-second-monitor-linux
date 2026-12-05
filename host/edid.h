/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 Md. Abdullah Al Mamun <HackerShohag@outlook.com>
 */
#ifndef EDID_H
#define EDID_H

#include <stddef.h>
#include <stdint.h>

#define EDID_MAX_MODES 20                /* 2 DTDs in block 0 + 6 per extension */
#define EDID_MAX_LEN   (128 * 4)         /* base block + up to 3 CTA-861 blocks */

struct edid_mode {
	int w, h; /* 60 Hz */
};

/* Build a valid EDID 1.4 (base block + CTA-861 extensions) advertising the
 * given modes, modes[0] being the preferred one. Returns the EDID length.
 *  name      : monitor name shown by GNOME (max 13 chars used)
 *  serial    : stable per-phone identity (GNOME keys monitors.xml on it)
 *  w_mm/h_mm : physical panel size, 0 if unknown
 */
size_t edid_build(uint8_t out[EDID_MAX_LEN], const char *name, const char *serial,
		  int w_mm, int h_mm, const struct edid_mode *modes, int n);

/* Fallback mode list for phones that do not report one (app protocol v1). */
int edid_default_modes(struct edid_mode out[EDID_MAX_MODES]);

#endif
