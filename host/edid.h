/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 Md. Abdullah Al Mamun <HackerShohag@outlook.com>
 */
#ifndef EDID_H
#define EDID_H

#include <stdint.h>

#define EDID_LEN 256 /* base block + CTA-861 extension */

/* Largest mode advertised, used for evdi's pixel limits. */
#define EDID_MAX_W 1920
#define EDID_MAX_H 1080

/* Build a valid EDID 1.4 (base block + CTA-861 extension).
 *  name      : monitor name shown by GNOME (max 13 chars used)
 *  serial    : stable per-phone identity (GNOME keys monitors.xml on it)
 *  w_mm/h_mm : physical panel size, 0 if unknown
 * Modes (all 60 Hz, 16:9): 960x540 (preferred, native qHD), 640x360, 800x450,
 * 854x480, 1024x576, 1280x720, 1366x768, 1600x900, 1920x1080.
 */
void edid_build(uint8_t out[EDID_LEN], const char *name, const char *serial,
		int w_mm, int h_mm);

#endif
