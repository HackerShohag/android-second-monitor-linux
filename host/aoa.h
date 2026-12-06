/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 Md. Abdullah Al Mamun <HackerShohag@outlook.com>
 */
#ifndef AOA_H
#define AOA_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <libusb-1.0/libusb.h>

/* Identity sent during the AOA handshake. The Android app's
 * res/xml/accessory_filter.xml must match manufacturer/model/version. */
#define AOA_MANUFACTURER "Shohag"
#define AOA_MODEL        "ArchUSBDisplay"
#define AOA_DESCRIPTION  "EVDI USB external display"
#define AOA_VERSION      "1.0"
/* No URI is sent on purpose: with one, a phone without the app shows a
 * "No installed apps work with this USB accessory" dialog on every plug-in.
 * Without it Android silently ignores the accessory. */
#define AOA_SERIAL       "evdi-aoa-display"

typedef struct {
	libusb_device_handle *h;
	uint8_t ep_in, ep_out;
} aoa_dev;

enum usb_find_result { FIND_NONE, FIND_NORMAL, FIND_ACCESSORY, FIND_AMBIGUOUS };

/* Locate the target phone by its USB serial number (read from sysfs, so no
 * device needs to be opened). serial == NULL selects the single Android
 * device present (already in accessory mode, or exposing an ADB interface).
 * On FIND_NORMAL/FIND_ACCESSORY *out holds a referenced libusb_device. */
enum usb_find_result usb_find(libusb_context *ctx, const char *serial,
			      libusb_device **out, char *found_serial, size_t len);

/* Send the AOA handshake; the phone re-enumerates in accessory mode. */
int aoa_switch(libusb_device *dev);

int aoa_open(libusb_device *dev, aoa_dev *out);
void aoa_close(aoa_dev *d);

/* Write the whole buffer, resuming after partial timeouts until timeout_ms
 * elapses. Returns 0 or a libusb error (LIBUSB_ERROR_TIMEOUT on stall). */
int aoa_write(aoa_dev *d, const uint8_t *buf, size_t len, unsigned timeout_ms);
int aoa_read(aoa_dev *d, uint8_t *buf, int len, int *got, unsigned timeout_ms);

bool usb_error_is_fatal(int err);

#endif
