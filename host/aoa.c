/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 Md. Abdullah Al Mamun <HackerShohag@outlook.com>
 */
#include "aoa.h"
#include "log.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#define GOOGLE_VID 0x18d1
#define AOA_GET_PROTOCOL 51
#define AOA_SEND_STRING  52
#define AOA_START        53

static bool is_accessory_pid(uint16_t vid, uint16_t pid)
{
	/* 2d00 accessory, 2d01 accessory+adb, 2d04/2d05 accessory+audio(+adb) */
	return vid == GOOGLE_VID &&
	       (pid == 0x2d00 || pid == 0x2d01 || pid == 0x2d04 || pid == 0x2d05);
}

/* sysfs name of a device, e.g. "1-2" or "3-1.4" */
static int sysfs_name(libusb_device *dev, char *buf, size_t len)
{
	uint8_t ports[8];
	int n = libusb_get_port_numbers(dev, ports, sizeof(ports));
	size_t off;

	if (n <= 0)
		return -1; /* root hub */
	off = snprintf(buf, len, "%u-%u", libusb_get_bus_number(dev), ports[0]);
	for (int i = 1; i < n && off < len; i++)
		off += snprintf(buf + off, len - off, ".%u", ports[i]);
	return 0;
}

static int sysfs_read(const char *dev, const char *attr, char *out, size_t len)
{
	char path[256];
	FILE *f;

	snprintf(path, sizeof(path), "/sys/bus/usb/devices/%s/%s", dev, attr);
	f = fopen(path, "re");
	if (!f)
		return -1;
	if (!fgets(out, (int)len, f)) {
		fclose(f);
		return -1;
	}
	fclose(f);
	out[strcspn(out, "\r\n")] = 0;
	return 0;
}

static bool has_adb_interface(libusb_device *dev)
{
	struct libusb_config_descriptor *cfg;
	bool adb = false;

	if (libusb_get_active_config_descriptor(dev, &cfg) != 0)
		return false;
	for (int i = 0; i < cfg->bNumInterfaces && !adb; i++)
		for (int a = 0; a < cfg->interface[i].num_altsetting; a++) {
			const struct libusb_interface_descriptor *id = &cfg->interface[i].altsetting[a];
			if (id->bInterfaceClass == 0xff && id->bInterfaceSubClass == 0x42 &&
			    id->bInterfaceProtocol == 0x01)
				adb = true;
		}
	libusb_free_config_descriptor(cfg);
	return adb;
}

enum usb_find_result usb_find(libusb_context *ctx, const char *serial,
			      libusb_device **out, char *found_serial, size_t len)
{
	libusb_device **list;
	ssize_t cnt = libusb_get_device_list(ctx, &list);
	enum usb_find_result res = FIND_NONE;
	int matches = 0;

	*out = NULL;
	for (ssize_t i = 0; i < cnt; i++) {
		struct libusb_device_descriptor desc;
		char name[64], sn[128];
		bool acc;

		if (libusb_get_device_descriptor(list[i], &desc) != 0)
			continue;
		if (sysfs_name(list[i], name, sizeof(name)) != 0)
			continue;
		if (sysfs_read(name, "serial", sn, sizeof(sn)) != 0)
			continue;
		acc = is_accessory_pid(desc.idVendor, desc.idProduct);

		if (serial) {
			if (strcmp(sn, serial) != 0)
				continue;
		} else if (!acc && !has_adb_interface(list[i])) {
			continue;
		}
		if (matches++ == 0) {
			*out = libusb_ref_device(list[i]);
			res = acc ? FIND_ACCESSORY : FIND_NORMAL;
			snprintf(found_serial, len, "%s", sn);
		}
	}
	libusb_free_device_list(list, 1);

	if (matches > 1) {
		libusb_unref_device(*out);
		*out = NULL;
		return FIND_AMBIGUOUS;
	}
	return res;
}

static int send_string(libusb_device_handle *h, uint16_t idx, const char *s)
{
	int r = libusb_control_transfer(h, LIBUSB_ENDPOINT_OUT | LIBUSB_REQUEST_TYPE_VENDOR,
					AOA_SEND_STRING, 0, idx, (unsigned char *)s,
					(uint16_t)(strlen(s) + 1), 1000);
	return r < 0 ? r : 0;
}

static int handshake(libusb_device *dev)
{
	libusb_device_handle *h;
	uint8_t proto[2] = { 0 };
	int r;

	r = libusb_open(dev, &h);
	if (r != 0) {
		log_err("cannot open phone for AOA handshake: %s (udev permissions?)",
			libusb_strerror(r));
		return r;
	}
	{
		r = libusb_control_transfer(h, LIBUSB_ENDPOINT_IN | LIBUSB_REQUEST_TYPE_VENDOR,
					    AOA_GET_PROTOCOL, 0, 0, proto, 2, 1000);
		if (r == LIBUSB_ERROR_TIMEOUT) {
			/* still busy reconfiguring USB (e.g. right after plug-in) */
			log_info("phone not answering USB requests yet");
			libusb_close(h);
			return r;
		}
		if (r < 2 || (proto[0] | proto[1] << 8) < 1) {
			log_err("phone does not support Android Open Accessory (r=%d)", r);
			libusb_close(h);
			return LIBUSB_ERROR_NOT_SUPPORTED;
		}
		log_info("AOA protocol version %d", proto[0] | proto[1] << 8);
		if ((r = send_string(h, 0, AOA_MANUFACTURER)) ||
		    (r = send_string(h, 1, AOA_MODEL)) ||
		    (r = send_string(h, 2, AOA_DESCRIPTION)) ||
		    (r = send_string(h, 3, AOA_VERSION)) ||
		    (r = send_string(h, 4, AOA_URI)) ||
		    (r = send_string(h, 5, AOA_SERIAL))) {
			log_err("AOA identification failed: %s", libusb_strerror(r));
			libusb_close(h);
			return r;
		}
	}
	r = libusb_control_transfer(h, LIBUSB_ENDPOINT_OUT | LIBUSB_REQUEST_TYPE_VENDOR,
				    AOA_START, 0, 0, NULL, 0, 1000);
	libusb_close(h);
	/* the device may drop off the bus before acknowledging */
	if (r < 0 && r != LIBUSB_ERROR_NO_DEVICE && r != LIBUSB_ERROR_IO &&
	    r != LIBUSB_ERROR_PIPE) {
		log_err("AOA start failed: %s", libusb_strerror(r));
		return r;
	}
	return 0;
}

int aoa_switch(libusb_device *dev) { return handshake(dev); }

int aoa_open(libusb_device *dev, aoa_dev *d)
{
	struct libusb_config_descriptor *cfg;
	const struct libusb_interface_descriptor *id;
	int r;

	memset(d, 0, sizeof(*d));
	r = libusb_open(dev, &d->h);
	if (r != 0) {
		log_err("cannot open accessory: %s", libusb_strerror(r));
		return r;
	}
	libusb_set_auto_detach_kernel_driver(d->h, 1);
	r = libusb_claim_interface(d->h, 0);
	if (r != 0) {
		log_err("cannot claim accessory interface: %s", libusb_strerror(r));
		goto fail;
	}
	r = libusb_get_active_config_descriptor(dev, &cfg);
	if (r != 0)
		goto fail;
	id = &cfg->interface[0].altsetting[0];
	for (int i = 0; i < id->bNumEndpoints; i++) {
		const struct libusb_endpoint_descriptor *ep = &id->endpoint[i];
		if ((ep->bmAttributes & 3) != LIBUSB_TRANSFER_TYPE_BULK)
			continue;
		if (ep->bEndpointAddress & LIBUSB_ENDPOINT_IN)
			d->ep_in = ep->bEndpointAddress;
		else
			d->ep_out = ep->bEndpointAddress;
	}
	libusb_free_config_descriptor(cfg);
	if (!d->ep_in || !d->ep_out) {
		log_err("accessory interface has no bulk endpoints");
		r = LIBUSB_ERROR_NOT_FOUND;
		goto fail;
	}
	return 0;
fail:
	libusb_close(d->h);
	d->h = NULL;
	return r;
}

void aoa_close(aoa_dev *d)
{
	if (!d->h)
		return;
	libusb_release_interface(d->h, 0);
	libusb_close(d->h);
	d->h = NULL;
}

static uint64_t now_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

int aoa_write(aoa_dev *d, const uint8_t *buf, size_t len, unsigned timeout_ms)
{
	uint64_t deadline = now_ms() + timeout_ms;
	size_t off = 0;

	while (off < len) {
		uint64_t now = now_ms();
		int xfer = 0, r;

		if (now >= deadline)
			return LIBUSB_ERROR_TIMEOUT;
		r = libusb_bulk_transfer(d->h, d->ep_out, (unsigned char *)buf + off,
					 (int)(len - off), &xfer, (unsigned)(deadline - now));
		off += xfer;
		if (r == 0 || (r == LIBUSB_ERROR_TIMEOUT && off < len && xfer > 0))
			continue;
		if (r != LIBUSB_ERROR_TIMEOUT)
			return r;
		/* timeout with nothing moved: let the loop's deadline check decide */
	}
	return 0;
}

int aoa_read(aoa_dev *d, uint8_t *buf, int len, int *got, unsigned timeout_ms)
{
	return libusb_bulk_transfer(d->h, d->ep_in, buf, len, got, timeout_ms);
}

bool usb_error_is_fatal(int err)
{
	return err == LIBUSB_ERROR_NO_DEVICE || err == LIBUSB_ERROR_IO ||
	       err == LIBUSB_ERROR_NOT_FOUND || err == LIBUSB_ERROR_ACCESS;
}
