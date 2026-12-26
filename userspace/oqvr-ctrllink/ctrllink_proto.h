/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * oqvr-ctrllink: controller wireless link packets and the controller report decoder.
 * Pure functions, no I/O; checked by oqvr-ctrllink --selftest and the host test.
 *
 * Host -> MCU (one packet per write to /dev/syncboss0): the packets of
 * q2p_cmds[] (wireless mode read GET_DATA 0xd2, the MCU firmware's build block
 * GET_DATA 0x40, and the beacon start and stop of the two command forms below),
 * the device-list read (GET_DATA 0x7e) and the relay packets of
 * q2p_build_relay() (reads of q2p_read_regs[], data ready = 0). Nothing else is
 * ever built.
 *
 * Beacon command forms (the MCU firmware changed the beacon command; the Quest
 * OS release the headset came from decides which form its firmware takes):
 *   legacy  start 85 [00] (len 1: force_single_slot 0), stop 86 (len 0);
 *   enable  start 85 [01 00], stop 85 [00 00] (len 2: enable, force_single_slot).
 * Both forms are answered with a 0x7d status 0 whether they did anything or
 * not, so the wireless mode read after each start (2 = beacon) and stop (0 =
 * idle) is the check. The other form is never sent as a retry: on the older
 * firmware [01] sets force_single_slot, on the newer one 85 [00] is a stop.
 *
 * GET_DATA 0x40 (read only): the MCU answers with its 105-byte build block;
 * bytes 84..95 are the firmware's 12-hex git commit. Only those 12 characters
 * are ever printed.
 *
 * MCU -> host: records of a 12-byte driver header + packet [type, seq, len, data].
 * Controller reports are type 0x8f with seq 0 on /dev/syncboss_stream0:
 *   @0x00 u64 controller id
 *   @0x08 u8 1, u8 device type (0x14 = Touch), u8 hand (0 left, 1 right), u8 8,
 *         u32 slot
 *   @0x10 8 bytes link info (u16, u8, 5 zero; not decoded)
 *   @0x18 items: u8 tag, u8 flags, data
 * Item header h = tag | flags << 8: field = (h & 0x1f) | ((h >> 6) & 0x20),
 * data length = (h >> 5) & 0x3f. Flags bit 4 marks
 * the rest of a field split over two consecutive reports of one controller;
 * flags bit 7 clear marks its first part, which ends a report (0x62+0x22 =
 * field 2, 0xc1+0x81 = field 1). Fields this decoder does not know are skipped.
 * Fields:
 *   0  u8 battery percent
 *   1  IMU (ICM-42686-P, 500 Hz): u48 time (us), i16 accel x,y,z (1024 per g,
 *      +-32 g), i16 gyro x,y,z (8.192 per deg/s, +-4000 dps)
 *   2  thumbstick: i16 x, i16 y (+-32767, 0 = centre)
 *   3  triggers: bits 0-11 index, bits 12-23 grip, /4095 (0xfff = released)
 *   4  buttons: bit 0 A/X, 1 B/Y, 2 stick click, 3 menu/system
 *   5  le16: touch bits 0-4 (A/X, B/Y, stick, trigger, thumbrest), proximity
 *      bits 5-9 (same order)
 *   6  u8, unknown
 *   11 LED config acknowledgement (12 B, tag 0x8b flags 0x81): le32 period_us, le32 on_time_us, le32 (signed)
 *      delay_us, the layout of register 0x28; oqvr-ctrllink re-writes register 0x28 when it differs
 *
 * LED schedule (all behind oqvr-ctrllink switches; the kernel refuses these packets until its allowlist has them):
 * SET_DATA 0xef (n x 17-byte NICE slot records) + SET_DATA 0x64 (commit), the relay write of register 0x28
 * {period, on-time, delay} to each controller, the relay read of register 0x28 (in_len 0), and the relay read
 * of the calibration blob, register 0x2b, with the 8-byte request {le32 offset, le32 len <= 32}.
 */
#ifndef CTRLLINK_PROTO_H
#define CTRLLINK_PROTO_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define Q2P_REC_HDR		12
#define Q2P_PKT_HDR		3
#define Q2P_TYPE_REPORT		0x8f
#define Q2P_TYPE_STATUS		0x7d
#define Q2P_ITEM_MODE		0xd2
#define Q2P_RPT_HDR		0x18
#define Q2P_NFIELDS		12
#define Q2P_FIELD_LEDCFG	11
#define Q2P_FIELD_MAX		18

#define Q2P_ITEM_FWVER		0x40
#define Q2P_FWVER_SHA_OFF	84
#define Q2P_FWVER_SHA_LEN	12

enum {
	Q2P_CMD_MODE, Q2P_CMD_BEACON_START, Q2P_CMD_BEACON_STOP, Q2P_CMD_BEACON_START_EN, Q2P_CMD_BEACON_STOP_EN,
	Q2P_CMD_FWVER, Q2P_NCMDS
};

/* The only packets oqvr-ctrllink ever writes; byte 1 (seq) is filled in, 1..253 */
static const uint8_t q2p_cmds[Q2P_NCMDS][5] = {
	{ 0x02, 0x00, 0x01, Q2P_ITEM_MODE },
	{ 0x85, 0x00, 0x01, 0x00 },
	{ 0x86, 0x00, 0x00 },
	{ 0x85, 0x00, 0x02, 0x01, 0x00 },
	{ 0x85, 0x00, 0x02, 0x00, 0x00 },
	{ 0x02, 0x00, 0x01, Q2P_ITEM_FWVER },
};
static const size_t q2p_cmd_len[Q2P_NCMDS] = { 4, 4, 3, 5, 5, 4 };
/* reply type each command waits for */
static const uint8_t q2p_cmd_reply[Q2P_NCMDS] = {
	Q2P_ITEM_MODE, Q2P_TYPE_STATUS, Q2P_TYPE_STATUS, Q2P_TYPE_STATUS, Q2P_TYPE_STATUS, Q2P_ITEM_FWVER
};

static inline size_t q2p_build(uint8_t *out, int cmd, uint8_t seq)
{
	if (cmd < 0 || cmd >= Q2P_NCMDS || seq < 1 || seq > 253)
		return 0;
	memcpy(out, q2p_cmds[cmd], q2p_cmd_len[cmd]);
	out[1] = seq;
	return q2p_cmd_len[cmd];
}

/* The beacon command forms; the names are the setting's words */
enum { Q2P_BEACON_LEGACY, Q2P_BEACON_ENABLE };
static const char *const q2p_beacon_names[] = { "legacy", "enable" };

/* The form a setting's first line names ("legacy" or "enable", an optional newline), else -1 */
static inline int q2p_beacon_form(const char *s, size_t n)
{
	int f;

	if (n && s[n - 1] == '\n')
		n--;
	for (f = Q2P_BEACON_LEGACY; f <= Q2P_BEACON_ENABLE; f++)
		if (n == strlen(q2p_beacon_names[f]) && !memcmp(s, q2p_beacon_names[f], n))
			return f;
	return -1;
}

/* The start (@start 1) or stop command of a form */
static inline int q2p_beacon_cmd(int form, int start)
{
	if (form == Q2P_BEACON_ENABLE)
		return start ? Q2P_CMD_BEACON_START_EN : Q2P_CMD_BEACON_STOP_EN;
	return start ? Q2P_CMD_BEACON_START : Q2P_CMD_BEACON_STOP;
}

/*
 * The git commit of a GET_DATA 0x40 reply's build block (@n bytes at @d): its
 * 12 hex characters at offset 84, lower case, into @out (13 bytes). 0 when the
 * reply is too short or those bytes are not hex (@out is then "").
 */
static inline int q2p_fw_sha(const uint8_t *d, size_t n, char *out)
{
	int i;

	out[0] = 0;
	if (n < Q2P_FWVER_SHA_OFF + Q2P_FWVER_SHA_LEN)
		return 0;
	for (i = 0; i < Q2P_FWVER_SHA_LEN; i++) {
		uint8_t c = d[Q2P_FWVER_SHA_OFF + i];

		if (c >= 'A' && c <= 'F')
			c += 'a' - 'A';
		if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) {
			out[0] = 0;
			return 0;
		}
		out[i] = (char)c;
	}
	out[Q2P_FWVER_SHA_LEN] = 0;
	return 1;
}

/*
 * Proximity sensor (--prox-cal), four packets:
 * SET_DATA item 0xd4 config version 1; SET_DATA item 0xcd le16 high
 * threshold, le16 low threshold, le16 cancellation (low < high); prox enable
 * 0xcb and disable 0xcc with no data. The MCU reports covered/uncovered as
 * type 0xcf (u8, not 0 = covered).
 */
#define Q2P_TYPE_PROXSTATE	0xcf
enum { Q2P_PROX_VERSION, Q2P_PROX_CAL, Q2P_PROX_ENABLE, Q2P_PROX_DISABLE, Q2P_NPROX };

static inline size_t q2p_build_prox(uint8_t *out, int what, uint8_t seq, unsigned int high, unsigned int low,
				    unsigned int canc)
{
	if (seq < 1 || seq > 253)
		return 0;
	out[1] = seq;
	switch (what) {
	case Q2P_PROX_VERSION:
		out[0] = 0x03; out[2] = 2; out[3] = 0xd4; out[4] = 1;
		return 5;
	case Q2P_PROX_CAL:
		if (high > 0xffff || canc > 0xffff || low >= high)
			return 0;
		out[0] = 0x03; out[2] = 7; out[3] = 0xcd;
		out[4] = high & 0xff; out[5] = high >> 8;
		out[6] = low & 0xff; out[7] = low >> 8;
		out[8] = canc & 0xff; out[9] = canc >> 8;
		return 10;
	case Q2P_PROX_ENABLE:
	case Q2P_PROX_DISABLE:
		out[0] = what == Q2P_PROX_ENABLE ? 0xcb : 0xcc; out[2] = 0;
		return 3;
	default:
		return 0;
	}
}

/*
 * Controller register relay (GET_DATA / SET_DATA item 0x8f): 20-byte header
 * le64 id, 8 zero, le16 timeout 0x960, zero, register; then data. A read sends
 * no data and gets a 0x8f reply (header echo + register data) with the same
 * seq; the only write is register 0x09 (data ready) = 0, reply 0x7d.
 */
#define Q2P_RELAY		0x8f
#define Q2P_RELAY_HDR		20
#define Q2P_RELAY_TIMEOUT	0x960
#define Q2P_REG_DATA_READY	0x09
#define Q2P_ITEM_DEVICES	0x7e
static const uint8_t q2p_read_regs[] = { 0x01, 0x02, 0x03, 0x0a, 0x24, 0x25, 0x28, 0x2f, 0x31, 0x32, 0x54, 0xb6 };

static inline int q2p_read_reg_ok(uint8_t reg)
{
	size_t i;

	for (i = 0; i < sizeof(q2p_read_regs); i++)
		if (q2p_read_regs[i] == reg)
			return 1;
	return 0;
}

/* GET_DATA 0x7e: the connected-device list */
static inline size_t q2p_build_devices(uint8_t *out, uint8_t seq)
{
	if (seq < 1 || seq > 253)
		return 0;
	out[0] = 0x02; out[1] = seq; out[2] = 1; out[3] = Q2P_ITEM_DEVICES;
	return 4;
}

/* A relay read of @reg (write = 0) or the data-ready write (write = 1, reg 0x09). 0 if not allowed. */
static inline size_t q2p_build_relay(uint8_t *out, int write, uint8_t seq, uint64_t id, uint8_t reg)
{
	int i;

	if (seq < 1 || seq > 253 || !id)
		return 0;
	if (write ? reg != Q2P_REG_DATA_READY : !q2p_read_reg_ok(reg))
		return 0;
	memset(out, 0, 4 + Q2P_RELAY_HDR + 1);
	out[0] = write ? 0x03 : 0x02;
	out[1] = seq;
	out[2] = 1 + Q2P_RELAY_HDR + (write ? 1 : 0);
	out[3] = Q2P_RELAY;
	for (i = 0; i < 8; i++)
		out[4 + i] = id >> (8 * i);
	out[4 + 16] = Q2P_RELAY_TIMEOUT & 0xff;
	out[4 + 17] = Q2P_RELAY_TIMEOUT >> 8;
	out[4 + 19] = reg;
	return 4 + Q2P_RELAY_HDR + (write ? 1 : 0);
}

/* ---- LED schedule: NICE slots, controller LED timing, calibration read ---- */

#define Q2P_ITEM_NICE_SLOTS	0xef
#define Q2P_ITEM_NICE_COMMIT	0x64
#define Q2P_REG_LED_CONFIG	0x28
#define Q2P_REG_CALIBRATION	0x2b
#define Q2P_CAL_SIZE		0x1fe0	/* 8160 B */
#define Q2P_CAL_CHUNK		32
#define Q2P_CAP_CONSTELLATION	0x2
#define Q2P_CAP_INACTIVE	0x8
#define Q2P_DEFAULT_SLOT_US	16666
#define Q2P_LED_DELAY_OFFSET	32	/* LED delay: fixed offset */
#define Q2P_LED_DELAY_BASE	9800	/* LED delay: base */
#define Q2P_LED_ONTIME_US	19	/* default LED on-time */
#define Q2P_LED_EXPOSURE_US	38
#define Q2P_LED_GAIN		0x30
#define Q2P_EXP_DEFAULT		0xffff	/* exposure / gain value "keep the default" */

/* One NICE slot as the host describes it (the 17-byte record carries period = center = 0, i.e. defaults) */
struct q2p_slot {
	uint8_t camset;		/* only camset 0 is built: record i carries tag i + 1 */
	uint32_t exposure_us;	/* 0xffff or 38..12000 */
	uint16_t gain;		/* 0xffff or 16..248 */
	uint16_t caps;		/* 0 or constellation 0x2 */
};

/*
 * The LED timing for a slot layout: the constellation slots
 * (caps 0x2) must be evenly spaced, the wrap from the last back to the first included;
 * period = n_slots * P / n_const, delay = 32 + 9800 + first * P (slot period P, default 16666 us).
 * Returns 0, or -22 (no constellation slot, uneven spacing, bad arguments).
 */
static inline int q2p_led_schedule(const struct q2p_slot *s, int n, uint32_t slot_us, uint32_t *period,
				   int32_t *delay)
{
	int i, first = -1, last = -1, prev = -1, spacing = 0, nconst = 0;

	if (n < 1 || n > 8 || slot_us < 1000 || slot_us > 100000)
		return -22;
	for (i = 0; i < n; i++) {
		if (!(s[i].caps & Q2P_CAP_CONSTELLATION))
			continue;
		if (first < 0)
			first = i;
		if (prev >= 0) {
			if (spacing && i - prev != spacing)
				return -22;
			spacing = i - prev;
		}
		prev = last = i;
		nconst++;
	}
	if (!nconst)
		return -22;
	if (nconst > 1 && first + n - last != spacing)
		return -22;
	*period = (uint32_t)n * slot_us / (uint32_t)nconst;
	*delay = Q2P_LED_DELAY_OFFSET + Q2P_LED_DELAY_BASE + first * (int32_t)slot_us;
	return 0;
}

/* The default mode: 4 slots, SLAM on 0 and 2 (defaults kept), LED frames on 1 and 3 (38 us, gain 0x30) */
static inline void q2p_default_slots(struct q2p_slot s[4])
{
	int i;

	for (i = 0; i < 4; i++) {
		s[i].camset = 0;
		s[i].exposure_us = i & 1 ? Q2P_LED_EXPOSURE_US : Q2P_EXP_DEFAULT;
		s[i].gain = i & 1 ? Q2P_LED_GAIN : Q2P_EXP_DEFAULT;
		s[i].caps = i & 1 ? Q2P_CAP_CONSTELLATION : 0;
	}
}

static inline void q2p_put_le(uint8_t *p, uint64_t v, int n)
{
	int i;

	for (i = 0; i < n; i++)
		p[i] = v >> (8 * i);
}

/*
 * SET_DATA 0xef: n (1..4) records {u8 tag, le32 period 0, le32 center 0, le32 exposure, le16 gain, le16 caps}.
 * Record i carries tag i + 1 (the tags of the MCU's own boot schedule, 1..4; the kernel accepts only these, in
 * order). The MCU asserts unless the length is a multiple of 17; it refuses n > 4. Caps 0 or 0x2 only (the
 * kernel refuses inactive 0x8). Returns the packet length, 0 if any value is outside these limits.
 */
static inline size_t q2p_build_nice_slots(uint8_t *out, uint8_t seq, const struct q2p_slot *s, int n)
{
	int i;

	if (seq < 1 || seq > 253 || n < 1 || n > 4)
		return 0;
	for (i = 0; i < n; i++) {
		if (s[i].camset != 0 || (s[i].caps != 0 && s[i].caps != Q2P_CAP_CONSTELLATION))
			return 0;
		if (s[i].exposure_us != Q2P_EXP_DEFAULT && (s[i].exposure_us < 38 || s[i].exposure_us > 12000))
			return 0;
		if (s[i].gain != Q2P_EXP_DEFAULT && (s[i].gain < 16 || s[i].gain > 248))
			return 0;
	}
	out[0] = 0x03;
	out[1] = seq;
	out[2] = 1 + 17 * n;
	out[3] = Q2P_ITEM_NICE_SLOTS;
	for (i = 0; i < n; i++) {
		uint8_t *r = out + 4 + 17 * i;

		r[0] = (uint8_t)(i + 1);
		q2p_put_le(r + 1, 0, 4);
		q2p_put_le(r + 5, 0, 4);
		q2p_put_le(r + 9, s[i].exposure_us, 4);
		q2p_put_le(r + 13, s[i].gain, 2);
		q2p_put_le(r + 15, s[i].caps & 0x7ff, 2);
	}
	return 4 + 17 * n;
}

/* SET_DATA 0x64, no data: commit the staged slots */
static inline size_t q2p_build_nice_commit(uint8_t *out, uint8_t seq)
{
	if (seq < 1 || seq > 253)
		return 0;
	out[0] = 0x03; out[1] = seq; out[2] = 1; out[3] = Q2P_ITEM_NICE_COMMIT;
	return 4;
}

static inline void q2p_relay_hdr(uint8_t *h, uint64_t id, uint8_t reg)
{
	memset(h, 0, Q2P_RELAY_HDR);
	q2p_put_le(h, id, 8);
	h[16] = Q2P_RELAY_TIMEOUT & 0xff;
	h[17] = Q2P_RELAY_TIMEOUT >> 8;
	h[19] = reg;
}

/*
 * Relay write of register 0x28 {le32 period_us, le32 on_time_us, le32 delay_us (signed)}, reply 0x7d.
 * Limits (the kernel's): period 16666..133336 us (n_slots x P / n_LED for 1..4 slots, P 16666..33334),
 * on-time 1..35 us (35 = the controllers' factory value), -period < delay < period.
 */
static inline size_t q2p_build_led_config(uint8_t *out, uint8_t seq, uint64_t id, uint32_t period,
					  uint32_t on_us, int32_t delay)
{
	if (seq < 1 || seq > 253 || !id || period < 16666 || period > 133336 || on_us < 1 || on_us > 35 ||
	    delay <= -(int32_t)period || delay >= (int32_t)period)
		return 0;
	out[0] = 0x03; out[1] = seq; out[2] = 1 + Q2P_RELAY_HDR + 12; out[3] = Q2P_RELAY;
	q2p_relay_hdr(out + 4, id, Q2P_REG_LED_CONFIG);
	q2p_put_le(out + 4 + Q2P_RELAY_HDR, period, 4);
	q2p_put_le(out + 4 + Q2P_RELAY_HDR + 4, on_us, 4);
	q2p_put_le(out + 4 + Q2P_RELAY_HDR + 8, (uint32_t)delay, 4);
	return 4 + Q2P_RELAY_HDR + 12;
}

/* Relay read of the calibration blob: request {le32 offset, le32 len}, 1 <= len <= 32, offset + len <= 8160 */
static inline size_t q2p_build_cal_read(uint8_t *out, uint8_t seq, uint64_t id, uint32_t off, uint32_t len)
{
	if (seq < 1 || seq > 253 || !id || len < 1 || len > Q2P_CAL_CHUNK || off > Q2P_CAL_SIZE ||
	    off + len > Q2P_CAL_SIZE)
		return 0;
	out[0] = 0x02; out[1] = seq; out[2] = 1 + Q2P_RELAY_HDR + 8; out[3] = Q2P_RELAY;
	q2p_relay_hdr(out + 4, id, Q2P_REG_CALIBRATION);
	q2p_put_le(out + 4 + Q2P_RELAY_HDR, off, 4);
	q2p_put_le(out + 4 + Q2P_RELAY_HDR + 4, len, 4);
	return 4 + Q2P_RELAY_HDR + 8;
}

/* full length of each field; 0 = not decoded (skipped as unknown) */
static const uint8_t q2p_field_len[Q2P_NFIELDS] = { 1, 18, 4, 3, 1, 2, 1, 0, 0, 0, 0, 12 };

static inline int q2p_item_len(uint8_t tag, uint8_t flags)
{
	return ((tag | flags << 8) >> 5) & 0x3f;
}

static inline int q2p_item_field(uint8_t tag, uint8_t flags)
{
	return (tag & 0x1f) | (((tag | flags << 8) >> 6) & 0x20);
}

struct q2p_ctrl {
	uint64_t id;
	int hand;			/* -1 until seen */
	uint8_t field[Q2P_NFIELDS][Q2P_FIELD_MAX];
	uint32_t seen;			/* bit per field with a value */
	uint8_t pend_field, pend_len;	/* first part of a split field */
	uint8_t pend[Q2P_FIELD_MAX];
	int pend_valid;
	/* counters */
	uint32_t reports, items, imu, bad, joined, unknown;
};

static inline uint64_t q2p_le(const uint8_t *p, int n)
{
	uint64_t v = 0;

	while (n--)
		v = v << 8 | p[n];
	return v;
}

static inline int16_t q2p_s16(const uint8_t *p)
{
	return (int16_t)(p[0] | p[1] << 8);
}

/* Register 0x28 / report field 11 layout */
struct q2p_ledcfg {
	uint32_t period_us, on_us;
	int32_t delay_us;
};

static inline struct q2p_ledcfg q2p_ledcfg_decode(const uint8_t *d)
{
	struct q2p_ledcfg c;

	c.period_us = (uint32_t)q2p_le(d, 4);
	c.on_us = (uint32_t)q2p_le(d + 4, 4);
	c.delay_us = (int32_t)(uint32_t)q2p_le(d + 8, 4);
	return c;
}

/*
 * Callback for each complete field: @c has the new value in c->field[f].
 * Returns nothing; used by the tool to print and by tests to count.
 */
typedef void (*q2p_field_cb)(void *ctx, struct q2p_ctrl *c, int f);

static inline void q2p_store(struct q2p_ctrl *c, int f, const uint8_t *d, int n,
			     q2p_field_cb cb, void *ctx)
{
	memcpy(c->field[f], d, n);
	c->seen |= 1u << f;
	if (f == 1)
		c->imu++;
	if (cb)
		cb(ctx, c, f);
}

/*
 * Decode one report payload (@d, @n bytes, after the packet header) into the
 * controller state for its id among @ctrls[@nctrl]. Returns the controller
 * index, or -1 for a malformed report or a full table (nothing changed except
 * the bad counter of a known controller).
 */
static inline int q2p_report(struct q2p_ctrl *ctrls, int nctrl, const uint8_t *d,
			     size_t n, q2p_field_cb cb, void *ctx)
{
	struct q2p_ctrl *c = NULL;
	uint64_t id;
	size_t o;
	int i, first = 1;

	if (n < Q2P_RPT_HDR)
		return -1;
	id = q2p_le(d, 8);
	for (i = 0; i < nctrl; i++) {
		if (ctrls[i].reports && ctrls[i].id == id) {
			c = &ctrls[i];
			break;
		}
	}
	if (!c) {
		for (i = 0; i < nctrl; i++)
			if (!ctrls[i].reports)
				break;
		if (i == nctrl)
			return -1;
		c = &ctrls[i];
		memset(c, 0, sizeof(*c));
		c->id = id;
	}
	c->reports++;
	c->hand = d[10];

	for (o = Q2P_RPT_HDR; o < n; first = 0) {
		uint8_t tag, flags;
		int len, f;

		if (o + 2 > n)
			goto bad;
		tag = d[o];
		flags = d[o + 1];
		len = q2p_item_len(tag, flags);
		if (!len || o + 2 + len > n)
			goto bad;
		f = q2p_item_field(tag, flags);
		c->items++;
		if (f >= Q2P_NFIELDS || !q2p_field_len[f]) {
			c->unknown++;
			c->pend_valid = 0;
			o += 2 + len;
			continue;
		}
		if (flags & 0x10) {
			/* rest of a split field: only as the first item, after its first part */
			if (first && c->pend_valid && c->pend_field == f &&
			    c->pend_len + len == q2p_field_len[f]) {
				uint8_t full[Q2P_FIELD_MAX];

				memcpy(full, c->pend, c->pend_len);
				memcpy(full + c->pend_len, d + o + 2, len);
				c->joined++;
				q2p_store(c, f, full, q2p_field_len[f], cb, ctx);
			}
			c->pend_valid = 0;
		} else if (!(flags & 0x80) && len < q2p_field_len[f]) {
			/* first part of a split field: must end the report */
			if (o + 2 + len != n)
				goto bad;
			memcpy(c->pend, d + o + 2, len);
			c->pend_len = len;
			c->pend_field = f;
			c->pend_valid = 1;
		} else if (len == q2p_field_len[f]) {
			q2p_store(c, f, d + o + 2, len, cb, ctx);
		} else {
			goto bad;
		}
		o += 2 + len;
	}
	return (int)(c - ctrls);
bad:
	c->bad++;
	c->pend_valid = 0;
	return -1;
}

/* Split a record stream into packets; returns bytes consumed (whole records only) */
typedef void (*q2p_pkt_cb)(void *ctx, uint8_t type, uint8_t seq, const uint8_t *data, size_t len);

static inline size_t q2p_records(const uint8_t *b, size_t n, q2p_pkt_cb cb, void *ctx)
{
	size_t off = 0;

	while (off + Q2P_REC_HDR + Q2P_PKT_HDR <= n) {
		size_t hl = b[off + 1], p = off + hl, ln;

		if (hl < 4 || p + Q2P_PKT_HDR > n)
			break;
		ln = b[p + 2];
		if (p + Q2P_PKT_HDR + ln > n)
			break;
		cb(ctx, b[p], b[p + 1], b + p + Q2P_PKT_HDR, ln);
		off = p + Q2P_PKT_HDR + ln;
	}
	return off;
}

/* Trigger pair: 12-bit a = low bits, b = high bits */
static inline void q2p_triggers(const uint8_t *f, int *a, int *b)
{
	*a = f[0] | (f[1] & 0x0f) << 8;
	*b = f[1] >> 4 | f[2] << 4;
}

#endif /* CTRLLINK_PROTO_H */
