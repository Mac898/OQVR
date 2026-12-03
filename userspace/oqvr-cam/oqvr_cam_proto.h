/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * oqvr-cam: syncboss camera packets and control0 reply parsing.
 * Pure functions, no I/O; checked by oqvr-cam --selftest.
 *
 * On-wire packet (userspace write to /dev/syncboss0, one packet per write):
 *   u8 type, u8 seq, u8 len, u8 data[len]
 * Reply records on /dev/syncboss_control0 (seq != 0): a driver header
 * (u8 version = 2, u8 header_length = 12, ...) and then the packet.
 * The MCU answers a camera command with type 0x7d, the same seq, len 4 and
 * a little-endian u32 status (0 = OK, 0x102 = unsupported opcode).
 *
 * Only these six packet types can be built here. q2_pkt_build() refuses
 * every other type, so no other opcode can reach the write path. SET_DATA
 * (type 0x03, item in data[0]) is built only for two items:
 *   0xa1 frame config: 03, seq, 1 + 37 * n, a1, n x 37-byte record, n = 1..4
 *   0xa3 frame rate:   03, seq, 1 + 8 * n, a3, n x {u32 mask, u32 period us},
 *                      n = 1..4, mask within cameras 0-3, period 16666..33334
 */
#ifndef Q2CAM_PROTO_H
#define Q2CAM_PROTO_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define Q2_OP_CAM_START		0x2c	/* u32 camera mask */
#define Q2_OP_CAM_STOP		0x2d	/* u32 camera mask */
#define Q2_OP_CAM_INIT		0x2e	/* u32 camera mask */
#define Q2_OP_CAM_TRIGGER	0xa2	/* n x {u64, u8}, n = 1..16 */
#define Q2_OP_CAM_SYNC		0xa4	/* n x {u32, u8}, n = 1..16 */
#define Q2_OP_SET_DATA		0x03	/* u8 item, item payload */

#define Q2_ITEM_FRAME_CONFIG	0xa1	/* n x 37-byte record, n = 1..4 */
#define Q2_ITEM_FRAME_RATE	0xa3	/* n x {u32 mask, u32 period us}, n = 1..4 */

#define Q2_OP_REPLY		0x7d	/* MCU -> host: u32 status */
#define Q2_STATUS_UNSUPPORTED	0x102u

#define Q2_PKT_HDR		3
#define Q2_PKT_MAX		(Q2_PKT_HDR + 255)
#define Q2_TRIG_ENTRY		9
#define Q2_SYNC_ENTRY		5
#define Q2_MAX_ENTRIES		16
#define Q2_NCAMS		4
#define Q2_CAM_MASK_ALL		0x0fu

/*
 * 0xa1 frame-config record, 37 bytes little-endian:
 *   u32 camera mask, u32 frame tag, u16 exposure us, u16 gain, u32 0,
 *   u8 n_extra, 20 bytes extra entries.
 * Only the default schedule's slot tags 1..4 (one slot per trigger pulse,
 * rotating), at most 4 records, n_extra 0 and all-zero tail bytes are built
 * or accepted. Outside these exposure and gain limits the MCU may assert
 * and reset; inside them a value it rejects is reverted.
 */
#define Q2_FC_REC		37
#define Q2_FC_MAX_RECS		4
#define Q2_FC_TAG_MIN		1u
#define Q2_FC_TAG_MAX		4u
#define Q2_FC_NTAGS		4	/* records q2_pkt_frame_config() sends */
#define Q2_FC_EXP_MIN		38
#define Q2_FC_EXP_MAX		12000
#define Q2_FC_GAIN_MIN		16
#define Q2_FC_GAIN_MAX		248

/*
 * 0xa3 frame-rate entry, 8 bytes little-endian: u32 camera mask (bit N =
 * camera N, applied to every camera in it), u32 shutter period in us. The
 * MCU takes a whole number of entries only. A rate also re-times the
 * controllers' LED cadence, so only the sensor's own range is built: 60 fps
 * (its maximum) down to 30 fps, the same bounds the kernel enforces.
 */
#define Q2_FR_REC		8
#define Q2_FR_MAX_RECS		4
#define Q2_FR_PERIOD_MIN	16666
#define Q2_FR_PERIOD_MAX	33334
#define Q2_SEQ_FRAME_RATE	0x16	/* its own id, apart from 0xa1's */

#define Q2_REC_VERSION		2
#define Q2_REC_HDR_MIN		12

/*
 * Fixed sequence id per command: one place to reconcile with the kernel's
 * write allowlist. All are non-zero, so the replies come back on control0.
 */
static inline uint8_t q2_seq_for(uint8_t op)
{
	switch (op) {
	case Q2_OP_CAM_INIT:	return 0x10;
	case Q2_OP_CAM_TRIGGER:	return 0x11;
	case Q2_OP_CAM_SYNC:	return 0x12;
	case Q2_OP_CAM_START:	return 0x13;
	case Q2_OP_CAM_STOP:	return 0x14;
	case Q2_OP_SET_DATA:	return 0x15;
	default:		return 0;
	}
}

static inline const char *q2_op_name(uint8_t op)
{
	switch (op) {
	case Q2_OP_CAM_INIT:	return "init";
	case Q2_OP_CAM_TRIGGER:	return "trigger";
	case Q2_OP_CAM_SYNC:	return "sync";
	case Q2_OP_CAM_START:	return "start";
	case Q2_OP_CAM_STOP:	return "stop";
	case Q2_OP_SET_DATA:	return "set_data";
	default:		return "?";
	}
}

/* A built packet's name: the op, or for SET_DATA its item. */
static inline const char *q2_pkt_name(const uint8_t *pkt)
{
	if (pkt[0] == Q2_OP_SET_DATA && pkt[2] >= 1)
		return pkt[3] == Q2_ITEM_FRAME_CONFIG ? "frame_config" :
		       pkt[3] == Q2_ITEM_FRAME_RATE ? "frame_rate" : "?";
	return q2_op_name(pkt[0]);
}

static inline void q2_put_le32(uint8_t *p, uint32_t v)
{
	p[0] = v & 0xff;
	p[1] = (v >> 8) & 0xff;
	p[2] = (v >> 16) & 0xff;
	p[3] = (v >> 24) & 0xff;
}

static inline void q2_put_le64(uint8_t *p, uint64_t v)
{
	q2_put_le32(p, (uint32_t)v);
	q2_put_le32(p + 4, (uint32_t)(v >> 32));
}

static inline uint32_t q2_get_le32(const uint8_t *p)
{
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 |
	       (uint32_t)p[3] << 24;
}

static inline uint64_t q2_get_le64(const uint8_t *p)
{
	return (uint64_t)q2_get_le32(p) | (uint64_t)q2_get_le32(p + 4) << 32;
}

static inline unsigned int q2_get_le16(const uint8_t *p)
{
	return (unsigned int)p[0] | (unsigned int)p[1] << 8;
}

/* One 0xa1 record within the limits above: 1 if valid, else 0. */
static inline int q2_fc_rec_ok(const uint8_t *r)
{
	uint32_t mask = q2_get_le32(r);
	unsigned int exp_us = q2_get_le16(r + 8), gain = q2_get_le16(r + 10);
	int i;

	if (!mask || (mask & ~Q2_CAM_MASK_ALL))
		return 0;
	if (q2_get_le32(r + 4) < Q2_FC_TAG_MIN ||
	    q2_get_le32(r + 4) > Q2_FC_TAG_MAX)
		return 0;
	if (exp_us < Q2_FC_EXP_MIN || exp_us > Q2_FC_EXP_MAX)
		return 0;
	if (gain < Q2_FC_GAIN_MIN || gain > Q2_FC_GAIN_MAX)
		return 0;
	for (i = 12; i < Q2_FC_REC; i++)
		if (r[i])
			return 0;
	return 1;
}

/* One 0xa3 entry within the limits above: 1 if valid, else 0. */
static inline int q2_fr_rec_ok(const uint8_t *r)
{
	uint32_t mask = q2_get_le32(r), per = q2_get_le32(r + 4);

	return mask && !(mask & ~Q2_CAM_MASK_ALL) &&
	       per >= Q2_FR_PERIOD_MIN && per <= Q2_FR_PERIOD_MAX;
}

/*
 * Build one packet. @data/@len is the payload (for SET_DATA the item byte
 * and the records). Returns the packet length, or -1 for a type outside the
 * six, a SET_DATA item other than 0xa1 and 0xa3, a bad payload length, a bad
 * mask or a value outside the limits above.
 * The shapes are checked here as well, not only in the callers.
 */
static inline int q2_pkt_build(uint8_t *out, size_t outsz, uint8_t op,
			       const uint8_t *data, size_t len)
{
	switch (op) {
	case Q2_OP_CAM_START:
	case Q2_OP_CAM_STOP:
	case Q2_OP_CAM_INIT: {
		uint32_t mask;

		if (len != 4)
			return -1;
		mask = q2_get_le32(data);
		if (!mask || (mask & ~Q2_CAM_MASK_ALL))
			return -1;
		break;
	}
	case Q2_OP_CAM_TRIGGER:
		if (!len || len % Q2_TRIG_ENTRY ||
		    len / Q2_TRIG_ENTRY > Q2_MAX_ENTRIES)
			return -1;
		break;
	case Q2_OP_CAM_SYNC:
		if (!len || len % Q2_SYNC_ENTRY ||
		    len / Q2_SYNC_ENTRY > Q2_MAX_ENTRIES)
			return -1;
		break;
	case Q2_OP_SET_DATA: {
		size_t k, rl;

		if (len < 1)
			return -1;
		rl = len - 1;
		if (data[0] == Q2_ITEM_FRAME_RATE) {
			if (!rl || rl % Q2_FR_REC || rl / Q2_FR_REC > Q2_FR_MAX_RECS)
				return -1;
			for (k = 1; k < len; k += Q2_FR_REC)
				if (!q2_fr_rec_ok(data + k))
					return -1;
			break;
		}
		if (data[0] != Q2_ITEM_FRAME_CONFIG)
			return -1;
		if (!rl || rl % Q2_FC_REC || rl / Q2_FC_REC > Q2_FC_MAX_RECS)
			return -1;
		for (k = 1; k < len; k += Q2_FC_REC)
			if (!q2_fc_rec_ok(data + k))
				return -1;
		break;
	}
	default:
		return -1;
	}
	if (outsz < Q2_PKT_HDR + len)
		return -1;
	out[0] = op;
	out[1] = op == Q2_OP_SET_DATA && data[0] == Q2_ITEM_FRAME_RATE ?
		 Q2_SEQ_FRAME_RATE : q2_seq_for(op);
	out[2] = (uint8_t)len;
	memcpy(out + Q2_PKT_HDR, data, len);
	return (int)(Q2_PKT_HDR + len);
}

/* 0x2e / 0x2c / 0x2d: [op, seq, 4, mask LE32] */
static inline int q2_pkt_mask(uint8_t *out, size_t outsz, uint8_t op,
			      uint32_t mask)
{
	uint8_t d[4];

	if (op != Q2_OP_CAM_INIT && op != Q2_OP_CAM_START &&
	    op != Q2_OP_CAM_STOP)
		return -1;
	q2_put_le32(d, mask);
	return q2_pkt_build(out, outsz, op, d, sizeof(d));
}

/*
 * 0xa2: one 9-byte entry per camera in @mask, in camera-id order:
 * {u64 LE shutter period in microseconds, u8 camera id}.
 * The entry size (9) is what the MCU checks; the meaning of the two fields
 * is not confirmed (see the task notes), so it lives only here.
 */
static inline int q2_pkt_trigger(uint8_t *out, size_t outsz, uint32_t mask,
				 uint64_t period_us)
{
	uint8_t d[Q2_TRIG_ENTRY * Q2_NCAMS];
	size_t n = 0;
	int id;

	if (!mask || (mask & ~Q2_CAM_MASK_ALL) || !period_us)
		return -1;
	for (id = 0; id < Q2_NCAMS; id++) {
		if (!(mask & (1u << id)))
			continue;
		q2_put_le64(d + n, period_us);
		d[n + 8] = (uint8_t)id;
		n += Q2_TRIG_ENTRY;
	}
	return q2_pkt_build(out, outsz, Q2_OP_CAM_TRIGGER, d, n);
}

/* 0xa4: one 5-byte entry per camera: {u32 LE camera bit, u8 mode}. */
static inline int q2_pkt_sync(uint8_t *out, size_t outsz, uint32_t mask,
			      uint8_t mode)
{
	uint8_t d[Q2_SYNC_ENTRY * Q2_NCAMS];
	size_t n = 0;
	int id;

	if (!mask || (mask & ~Q2_CAM_MASK_ALL))
		return -1;
	for (id = 0; id < Q2_NCAMS; id++) {
		if (!(mask & (1u << id)))
			continue;
		q2_put_le32(d + n, 1u << id);
		d[n + 4] = mode;
		n += Q2_SYNC_ENTRY;
	}
	return q2_pkt_build(out, outsz, Q2_OP_CAM_SYNC, d, n);
}

/*
 * SET_DATA 0xa1: four records {mask, tag 1..4, exposure us, gain, 0,
 * n_extra 0, 20 x 0}, one per slot of the rotating schedule, the same
 * exposure and gain in each, for the cameras in @mask (bit N = the camera on
 * CSIPHY N, as for 0x2c): 03 15 95 a1 <4 records>, 152 bytes.
 */
static inline int q2_pkt_frame_config(uint8_t *out, size_t outsz,
				      uint32_t mask, unsigned int exp_us,
				      unsigned int gain)
{
	uint8_t d[1 + Q2_FC_NTAGS * Q2_FC_REC];
	int k;

	if (exp_us > 0xffff || gain > 0xffff)
		return -1;
	memset(d, 0, sizeof(d));
	d[0] = Q2_ITEM_FRAME_CONFIG;
	for (k = 0; k < Q2_FC_NTAGS; k++) {
		uint8_t *r = d + 1 + k * Q2_FC_REC;

		q2_put_le32(r, mask);
		q2_put_le32(r + 4, Q2_FC_TAG_MIN + (uint32_t)k);
		r[8] = exp_us & 0xff;
		r[9] = (exp_us >> 8) & 0xff;
		r[10] = gain & 0xff;
		r[11] = (gain >> 8) & 0xff;
	}
	return q2_pkt_build(out, outsz, Q2_OP_SET_DATA, d, sizeof(d));
}

/*
 * SET_DATA 0xa3: one entry {@mask, @period_us} for all the cameras in
 * @mask: 03 16 09 a3 <le32 mask> <le32 period>, 12 bytes.
 */
static inline int q2_pkt_frame_rate(uint8_t *out, size_t outsz, uint32_t mask,
				    uint64_t period_us)
{
	uint8_t d[1 + Q2_FR_REC];

	if (period_us > 0xffffffffu)
		return -1;
	d[0] = Q2_ITEM_FRAME_RATE;
	q2_put_le32(d + 1, mask);
	q2_put_le32(d + 5, (uint32_t)period_us);
	return q2_pkt_build(out, outsz, Q2_OP_SET_DATA, d, sizeof(d));
}

/* FNV-1a over 32-bit words: a short fingerprint of a row's pixel values. */
static inline uint32_t q2_fnv1a(uint32_t h, unsigned int v)
{
	int i;

	for (i = 0; i < 4; i++) {
		h ^= (v >> (8 * i)) & 0xff;
		h *= 16777619u;
	}
	return h;
}
#define Q2_FNV1A_INIT	2166136261u

/* 30 Hz -> 33333 us; 0 for a rate outside 1..120 Hz */
static inline uint64_t q2_period_us(unsigned int hz)
{
	if (hz < 1 || hz > 120)
		return 0;
	return 1000000u / hz;
}

/*
 * Parse one control0 record. Returns 1 and fills @seq/@status when it is a
 * well-formed 0x7d reply with a 4-byte payload, 0 for any other well-formed
 * packet, -1 for a malformed record.
 */
static inline int q2_parse_reply(const uint8_t *rec, size_t len, uint8_t *seq,
				 uint32_t *status)
{
	size_t h, plen;
	const uint8_t *p;

	if (len < Q2_REC_HDR_MIN + Q2_PKT_HDR)
		return -1;
	if (rec[0] != Q2_REC_VERSION)
		return -1;
	h = rec[1];
	if (h < Q2_REC_HDR_MIN || len < h + Q2_PKT_HDR)
		return -1;
	p = rec + h;
	plen = p[2];
	if (len < h + Q2_PKT_HDR + plen)
		return -1;
	if (p[0] != Q2_OP_REPLY || plen != 4)
		return 0;
	*seq = p[1];
	*status = q2_get_le32(p + Q2_PKT_HDR);
	return 1;
}

/*
 * One record of a syncboss stream reader (stream0 or control0): the driver
 * header (u8 version 2, u8 header length >= 12, u8 from-driver, u8 time
 * offset status, le64 offset us), then the packet (u8 type, u8 seq, u8 len,
 * data). Returns the record's length and sets @hlen, or 0 when @len holds
 * only part of it, or -1 when @rec is no record start.
 */
static inline int q2_rec_split(const uint8_t *rec, size_t len, size_t *hlen)
{
	size_t h;

	if (len < 2)
		return 0;
	if (rec[0] != Q2_REC_VERSION || rec[1] < Q2_REC_HDR_MIN || rec[1] > 64)
		return -1;
	h = rec[1];
	if (len < h + Q2_PKT_HDR || len < h + Q2_PKT_HDR + rec[h + 2])
		return 0;
	*hlen = h;
	return (int)(h + Q2_PKT_HDR + rec[h + 2]);
}

/* Parse "0,2" or "all" into a camera mask; 0 on error. */
static inline uint32_t q2_parse_cams(const char *s)
{
	uint32_t mask = 0;

	if (!strcmp(s, "all"))
		return Q2_CAM_MASK_ALL;
	while (*s) {
		if (*s < '0' || *s > '3')
			return 0;
		if (mask & (1u << (*s - '0')))
			return 0;
		mask |= 1u << (*s - '0');
		s++;
		if (*s == ',') {
			s++;
			if (!*s)
				return 0;
		} else if (*s) {
			return 0;
		}
	}
	return mask;
}

/* Unpack MIPI RAW10 (4 pixels in 5 bytes) pixel @x of a line. */
static inline unsigned int q2_y10p_pixel(const uint8_t *line, unsigned int x)
{
	const uint8_t *g = line + (x / 4) * 5;
	unsigned int k = x % 4;

	return (unsigned int)g[k] << 2 | ((g[4] >> (2 * k)) & 3);
}

/*
 * Row 0 is the OV7251's embedded line: each 8-bit register value appears as
 * one sample (x 4 in a 10-bit sample, as is in an 8-bit one). Values 6 and 7
 * are the exposure in lines (high, low byte); one line is about 19 us
 * (52 lines ~ 1000 us). Values 3..5 follow the gain.
 */
#define Q2_ROW0_EXP_HI		6
#define Q2_ROW0_EXP_LO		7
#define Q2_LINE_US		19

static inline unsigned int q2_row0_reg(unsigned int v, int bits)
{
	return (bits == 10 ? v >> 2 : v) & 0xff;
}

static inline unsigned int q2_row0_lines(unsigned int hi, unsigned int lo,
					 int bits)
{
	return q2_row0_reg(hi, bits) << 8 | q2_row0_reg(lo, bits);
}

/*
 * Exposure change after a frame-config send, from one flag per frame after
 * it (1 = its exposure lines differ from the last frame before it):
 * none (no frame changed, or no frame after), all (every frame changed from
 * the first, second or third one on: the update lands within 1-2 frames),
 * 1in4 (at least two changed frames, exactly every 4th one from the first
 * changed: one slot of the four), other.
 */
enum { Q2_FCP_NONE, Q2_FCP_ALL, Q2_FCP_1IN4, Q2_FCP_OTHER };

static inline int q2_fc_pattern(const uint8_t *changed, unsigned int m)
{
	unsigned int i, first = m, n = 0, all = 1, every4 = 1;

	for (i = 0; i < m; i++)
		if (changed[i]) {
			if (first == m)
				first = i;
			n++;
		}
	if (!n)
		return Q2_FCP_NONE;
	for (i = first; i < m; i++) {
		if (!changed[i])
			all = 0;
		if (!!changed[i] != ((i - first) % 4 == 0))
			every4 = 0;
	}
	if (all && first <= 2)
		return Q2_FCP_ALL;
	if (every4 && n >= 2)
		return Q2_FCP_1IN4;
	return Q2_FCP_OTHER;
}

static inline const char *q2_fc_pattern_name(int p)
{
	switch (p) {
	case Q2_FCP_NONE:	return "none";
	case Q2_FCP_ALL:	return "all";
	case Q2_FCP_1IN4:	return "1in4";
	default:		return "other";
	}
}

#endif /* Q2CAM_PROTO_H */
