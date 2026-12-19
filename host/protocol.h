/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 Md. Abdullah Al Mamun <HackerShohag@outlook.com>
 */
/* Wire protocol between the host daemon and the Android app.
 *
 * Every message on the AOA bulk pipe starts with a 12-byte big-endian header:
 *   u32 magic  ("EAO1")
 *   u8  type
 *   u8  flags
 *   u16 reserved (0)
 *   u32 payload length
 * The receiver resynchronises on the magic if it ever loses framing.
 */
#ifndef PROTOCOL_H
#define PROTOCOL_H

#include <stdint.h>

#define PROTO_MAGIC    0x45414F31u /* "EAO1" */
#define PROTO_VERSION  2
#define PROTO_HDR_LEN  12
#define PROTO_MAX_CTRL 1024        /* largest control payload accepted */

enum {
	/* host -> phone */
	MSG_CONFIG   = 0x01, /* u16 width, u16 height, u16 fps, u16 reserved: new stream */
	MSG_VIDEO    = 0x02, /* one H.264 Annex-B access unit; flags & FLAG_KEYFRAME  */
	MSG_PING     = 0x03, /* keep-alive, no payload                                 */
	MSG_GOODBYE  = 0x04, /* host is shutting down, phone app should close          */
	MSG_AUDIO_CONFIG = 0x05, /* u32 rate, u8 channels, u8 format (1 = s16le)        */
	MSG_AUDIO    = 0x06, /* interleaved PCM in the configured format                */

	/* phone -> host */
	MSG_HELLO    = 0x81, /* u16 version, u16 width, u16 height, u16 xdpi, u16 ydpi,
	                        u8 name_len, name[name_len]: app is ready to display.
	                        v2 appends: u8 flags (HELLO_AUDIO), u8 mode_count,
	                        mode_count x (u16 width, u16 height), preferred first,
	                        then optionally u8 desc_len, desc[desc_len]: a
	                        readable phone name ("Samsung SM-G532G/DS (grandpplte)") */
	MSG_KEYFRAME = 0x82, /* decoder needs an IDR frame                             */
	MSG_BYE      = 0x83, /* app is going away; optional payload: u8 reason (BYE_*) */
};

/* MSG_BYE reasons. No payload (apps before 1.2.6) means BYE_PAUSED. */
#define BYE_PAUSED 1 /* screen off or a call: the app comes back, keep the link    */
#define BYE_LEFT   2 /* the user closed or left the app: hand the phone back to USB */

#define FLAG_KEYFRAME 0x01
#define HELLO_AUDIO   0x01 /* phone can play MSG_AUDIO */

static inline void proto_put_u16(uint8_t *p, uint16_t v) { p[0] = v >> 8; p[1] = v; }
static inline void proto_put_u32(uint8_t *p, uint32_t v)
{
	p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v;
}
static inline uint16_t proto_get_u16(const uint8_t *p) { return (uint16_t)(p[0] << 8 | p[1]); }
static inline uint32_t proto_get_u32(const uint8_t *p)
{
	return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static inline void proto_header(uint8_t *hdr, uint8_t type, uint8_t flags, uint32_t len)
{
	proto_put_u32(hdr, PROTO_MAGIC);
	hdr[4] = type;
	hdr[5] = flags;
	hdr[6] = hdr[7] = 0;
	proto_put_u32(hdr + 8, len);
}

#endif
