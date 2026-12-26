// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * oqvr-ctrllink: wake the paired Quest 2 Touch controllers on the mainline syncboss
 * driver and print their reports.
 *
 *   oqvr-ctrllink [--seconds N] [--quiet] [--raw] [--no-enum]    N = 1..120, default 20
 *   oqvr-ctrllink --prox-cal HIGH,LOW,CANC [--seconds N]
 *   oqvr-ctrllink ... [--cal-read [--cal-out DIR]] [--led-schedule [--led-ontime US] [--led-delay-adj US]]
 *   oqvr-ctrllink --selftest
 *
 * Order: open control0 and stream0, then syncboss0 (the MCU starts); read the
 * MCU firmware's git commit (GET_DATA 0x40, its 12 hex characters only); read the
 * wireless mode (GET_DATA 0xd2); beacon start in the form of /tmp/oqvr/beacon_form
 * (ctrllink_proto.h: legacy 85 [00], enable 85 [01 00]; no file = legacy) and the
 * mode read again (`beacon FORM: mode N after start`, 2 expected); unless --no-enum,
 * once controllers report (at most 8 s): the connected-device list (GET_DATA
 * 0x7e) and per controller the version, capability, battery and IMU info/config
 * registers (relay reads, raw bytes printed) and data ready (relay write of
 * register 0x09 = 0); decode the 0x8f
 * reports for N seconds (button/touch/battery changes as they happen, stick
 * and triggers at most 10 per second per controller, a summary every second);
 * beacon stop in the same form (legacy 86, enable 85 [00 00]); read the mode
 * again (`beacon FORM: mode N after stop`, 0 expected); close (the driver shuts
 * the MCU down). SIGINT/SIGTERM end the capture early and still stop the beacon.
 * A mode other than the expected one is printed as a mismatch and makes the exit
 * code 1; the other form is never tried.
 * Writes only the packets of q2p_cmds[], the device-list read and the
 * relay packets q2p_build_relay() builds; with --cal-read also the register 0x2b
 * reads of q2p_build_cal_read(), with --led-schedule the 0xef / 0x64 / register
 * 0x28 packets of q2p_build_nice_slots(), q2p_build_nice_commit() and
 * q2p_build_led_config().
 *
 * --cal-read: after the enumeration, read each controller's calibration blob (register 0x2b, 255 relay
 * reads of 32 bytes) and print its shape (JSON length, non-zero bytes in the padding, CRC-32 of the blob and
 * of the cached form le64 length + blob) so it can be compared with a cached copy without printing it;
 * --cal-out DIR also writes DIR/<id as %016llx>.bin (the cached form, mode 600; meant for a RAM directory).
 *
 * --led-schedule: configure the NICE slots as the default mode does (SET_DATA 0xef: 4 slots, LED frames
 * on slots 1 and 3 at 38 us and gain 0x30, SLAM slots 0 and 2 left at their defaults; SET_DATA 0x64 commit),
 * compute the controller LED timing from that layout (q2p_led_schedule: 33332 us period, 26498 us delay at the
 * default 16666 us slot) and write it to each controller (relay write of register 0x28, on-time --led-ontime,
 * default 19 us; --led-delay-adj adds to the delay, to find its reference), then read register 0x28 back.
 * The write is repeated when a controller first reports, when it reports again after a gap of more than 1 s
 * (it reconnected), and when its LED config acknowledgement (report field 11) differs (at most once a second).
 * A packet the kernel refuses (EPERM, no allowlist entry) ends that feature with an error; the capture goes on.
 * The slot config lives in MCU RAM only and goes with the MCU shutdown at close. The cameras stay at their
 * default 60 fps (P = 16666 us; LED frames at 30 Hz, SLAM at 30 sets/s); oqvr-ctrllink never sends a frame rate
 * (0xa3): the kernel refuses 0xa3 on a stream after an 0xef, so whatever sets the rate goes first. With LED slots
 * active the camera exposure loop must address 0xa1 to the SLAM slot tags (1 and 3) only. 120 fps (P = 8333 us)
 * is a later option: the kernel's 0xa3 range starts at 16666 us today.
 *
 * --prox-cal: the proximity sensor instead of the controllers (no beacon):
 * the config version, the unit's calibration (high and low threshold,
 * cancellation; no default, low < high), prox enable; for N seconds print each
 * covered/uncovered report (type 0xcf); prox disable; close. Writes only the
 * four q2p_build_prox() packets.
 */
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "ctrllink_proto.h"

#define DEV_MCU		"/dev/syncboss0"
#define DEV_STREAM	"/dev/syncboss_stream0"
#define DEV_CONTROL	"/dev/syncboss_control0"
#define MAXCTRL		4
#define REPLY_MS	3000
/* The beacon command form, one line `legacy` or `enable`, written by the init from the launch's setting */
#define BEACON_FILE	"/tmp/oqvr/beacon_form"

static volatile sig_atomic_t stop_req;
static int quiet, raw, no_enum;
static struct q2p_ctrl ctrls[MAXCTRL];
static uint64_t t0_ns;
static uint32_t other_types[256];
static int prox, prox_state = -1;
static int cal_read;
static const char *cal_out;
static int led_sched, led_ready, led_delay_adj;
static unsigned int led_on = Q2P_LED_ONTIME_US;
static struct q2p_ledcfg led_want;
static uint64_t led_sent_ns[MAXCTRL], last_rpt_ns[MAXCTRL];
static int led_resend[MAXCTRL];
static uint32_t led_sends[MAXCTRL], ledcfg_seen[MAXCTRL], ledcfg_mismatch[MAXCTRL];
static unsigned int prox_high, prox_low, prox_canc, prox_reports, prox_changes;

static void on_prox(const uint8_t *d, size_t n);

static uint64_t now_ns(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000000ull + ts.tv_nsec;
}

static double tsec(void)
{
	return (now_ns() - t0_ns) / 1e9;
}

static void on_signal(int s)
{
	(void)s;
	stop_req = 1;
}

static const char *hand_name(int h)
{
	return h == 0 ? "L" : h == 1 ? "R" : "?";
}

struct printstate {
	uint64_t last_axis_ns[MAXCTRL];
	uint8_t last[MAXCTRL][Q2P_NFIELDS][Q2P_FIELD_MAX];
	uint32_t printed[MAXCTRL];
};

static struct printstate ps;

static void on_field(void *ctx, struct q2p_ctrl *c, int f)
{
	int i = (int)(c - ctrls), a, b;
	uint64_t t = now_ns();
	const uint8_t *v = c->field[f];

	(void)ctx;
	if (f == Q2P_FIELD_LEDCFG) {
		struct q2p_ledcfg lc = q2p_ledcfg_decode(v);
		int bad = led_ready && (lc.period_us != led_want.period_us || lc.on_us != led_want.on_us ||
					lc.delay_us != led_want.delay_us);

		ledcfg_seen[i]++;
		if (bad) {
			ledcfg_mismatch[i]++;
			led_resend[i] = 1;
		}
		printf("oqvr-ctrllink %.3f %s ledcfg period %u on %u delay %d%s\n", tsec(), hand_name(c->hand),
		       lc.period_us, lc.on_us, lc.delay_us, bad ? " (mismatch: re-send)" : "");
		return;
	}
	if (quiet || f == 1)
		return;
	if (!memcmp(ps.last[i][f], v, q2p_field_len[f]) && (ps.printed[i] & 1u << f))
		return;
	if (f == 2 || f == 3) {
		if (t - ps.last_axis_ns[i] < 100000000ull)
			return;
		ps.last_axis_ns[i] = t;
	}
	memcpy(ps.last[i][f], v, q2p_field_len[f]);
	ps.printed[i] |= 1u << f;
	switch (f) {
	case 0:
		printf("oqvr-ctrllink %.3f %s battery %u\n", tsec(), hand_name(c->hand), v[0]);
		break;
	case 2:
		printf("oqvr-ctrllink %.3f %s stick %d %d\n", tsec(), hand_name(c->hand), q2p_s16(v),
		       q2p_s16(v + 2));
		break;
	case 3:
		q2p_triggers(v, &a, &b);
		printf("oqvr-ctrllink %.3f %s triggers index %.3f grip %.3f\n", tsec(), hand_name(c->hand),
		       1.0 - a / 4095.0, 1.0 - b / 4095.0);
		break;
	case 4:
		printf("oqvr-ctrllink %.3f %s buttons 0x%02x%s%s%s%s\n", tsec(), hand_name(c->hand), v[0],
		       v[0] & 1 ? (c->hand ? " A" : " X") : "", v[0] & 2 ? (c->hand ? " B" : " Y") : "",
		       v[0] & 4 ? " stick" : "", v[0] & 8 ? " menu" : "");
		break;
	case 5:
		printf("oqvr-ctrllink %.3f %s touch 0x%04x\n", tsec(), hand_name(c->hand), v[0] | v[1] << 8);
		break;
	default:
		printf("oqvr-ctrllink %.3f %s field%d %02x\n", tsec(), hand_name(c->hand), f, v[0]);
	}
}

static void on_stream_pkt(void *ctx, uint8_t type, uint8_t seq, const uint8_t *d, size_t n)
{
	size_t i;

	(void)ctx;
	if (type == Q2P_TYPE_REPORT && seq == 0) {
		if (raw) {
			printf("oqvr-ctrllink raw %.3f", tsec());
			for (i = 0; i < n; i++)
				printf(" %02x", d[i]);
			printf("\n");
		}
		int k = q2p_report(ctrls, MAXCTRL, d, n, on_field, NULL);

		if (k >= 0) {
			uint64_t t = now_ns();

			/* reports again after a gap: the controller reconnected, its LED timing is re-sent */
			if (last_rpt_ns[k] && t - last_rpt_ns[k] > 1000000000ull)
				led_resend[k] = 1;
			last_rpt_ns[k] = t;
		}
	} else if (type == Q2P_TYPE_PROXSTATE) {
		on_prox(d, n);
	} else if (type != 0x50 && type != 0x51) {
		if (!other_types[type]++)
			printf("oqvr-ctrllink %.3f stream type 0x%02x seq %u len %zu (first)\n", tsec(), type, seq, n);
	}
}

struct waitreply {
	uint8_t seq, type;
	uint8_t got_type;	/* type of the reply taken: type, or 0x7d for a relay read the MCU refused */
	int got;
	uint8_t data[255];
	size_t len;
};

static void on_control_pkt(void *ctx, uint8_t type, uint8_t seq, const uint8_t *d, size_t n)
{
	struct waitreply *w = ctx;

	if (w && !w->got && seq == w->seq &&
	    (type == w->type || ((w->type == Q2P_RELAY || w->type == Q2P_ITEM_FWVER) && type == Q2P_TYPE_STATUS))) {
		w->got = 1;
		w->got_type = type;
		w->len = n;
		memcpy(w->data, d, n);
		return;
	}
	if (type == Q2P_TYPE_PROXSTATE) {
		on_prox(d, n);
		return;
	}
	/* other control traffic: type, seq and length only */
	printf("oqvr-ctrllink %.3f control type 0x%02x seq %u len %zu\n", tsec(), type, seq, n);
}

static uint8_t sbuf[1 << 16], cbuf[4096];
static size_t sfill;

static void drain_stream(int fd)
{
	ssize_t r;
	size_t used;

	for (;;) {
		r = read(fd, sbuf + sfill, sizeof(sbuf) - sfill);
		if (r <= 0)
			return;
		sfill += r;
		used = q2p_records(sbuf, sfill, on_stream_pkt, NULL);
		memmove(sbuf, sbuf + used, sfill - used);
		sfill -= used;
	}
}

static void drain_control(int fd, struct waitreply *w)
{
	ssize_t r;

	for (;;) {
		r = read(fd, cbuf, sizeof(cbuf));
		if (r <= 0)
			return;
		q2p_records(cbuf, r, on_control_pkt, w);
	}
}

/* Send a built packet and wait for a reply of @rtype with its seq. Returns 0 and fills @w, or -1. */
static int send_wait(int mcu, int ctl, int stream, const uint8_t *pkt, size_t len, uint8_t rtype,
		     const char *name, struct waitreply *w)
{
	uint64_t deadline;

	memset(w, 0, sizeof(*w));
	w->seq = pkt[1];
	w->type = rtype;
	if (!len || write(mcu, pkt, len) != (ssize_t)len) {
		int e = errno;

		printf("oqvr-ctrllink %.3f %s: write failed: %s%s\n", tsec(), name, len ? strerror(e) : "not built",
		       len && e == EPERM ? " (refused by the kernel: no allowlist entry)" : "");
		return -1;
	}
	deadline = now_ns() + REPLY_MS * 1000000ull;
	while (!w->got && now_ns() < deadline) {
		struct pollfd p[2] = { { ctl, POLLIN, 0 }, { stream, POLLIN, 0 } };

		poll(p, 2, 50);
		drain_control(ctl, w);
		drain_stream(stream);
	}
	if (!w->got) {
		printf("oqvr-ctrllink %.3f %s: no reply in %d ms\n", tsec(), name, REPLY_MS);
		return -1;
	}
	return 0;
}

/* Next sequence number 10..253 (1..9 belong to the fixed commands) */
static uint8_t next_seq(uint8_t *seq)
{
	uint8_t s = *seq < 10 || *seq > 253 ? 10 : *seq;

	*seq = s == 253 ? 10 : s + 1;
	return s;
}

static uint32_t crc32_update(uint32_t c, const uint8_t *d, size_t n)
{
	size_t i;
	int k;

	c = ~c;
	for (i = 0; i < n; i++) {
		c ^= d[i];
		for (k = 0; k < 8; k++)
			c = c >> 1 ^ (0xedb88320u & -(c & 1));
	}
	return ~c;
}

static uint8_t calbuf[MAXCTRL][Q2P_CAL_SIZE];

/* --cal-read: the calibration blob of every reporting controller, 32 bytes per relay read */
static int read_calibration(int mcu, int ctl, int stream, uint8_t *seq)
{
	struct waitreply w;
	uint8_t pkt[64], len8[8];
	char what[64];
	int i, rc = 0;

	for (i = 0; i < MAXCTRL; i++) {
		struct q2p_ctrl *c = &ctrls[i];
		uint8_t *b = calbuf[i];
		uint32_t off, j, nz = 0;
		size_t n;

		if (!c->reports)
			continue;
		for (off = 0; off < Q2P_CAL_SIZE; off += Q2P_CAL_CHUNK) {
			n = q2p_build_cal_read(pkt, next_seq(seq), c->id, off, Q2P_CAL_CHUNK);
			snprintf(what, sizeof(what), "%s cal read @%u", hand_name(c->hand), off);
			if (send_wait(mcu, ctl, stream, pkt, n, Q2P_RELAY, what, &w) != 0)
				break;
			if (w.got_type == Q2P_TYPE_STATUS) {
				printf("oqvr-ctrllink %.3f %s: status 0x%" PRIx64 " (no data)\n", tsec(), what,
				       w.len >= 4 ? q2p_le(w.data, 4) : (uint64_t)-1);
				break;
			}
			/* header echo, then 32 bytes; also accept the request echoed after the header */
			if (w.len == Q2P_RELAY_HDR + Q2P_CAL_CHUNK)
				memcpy(b + off, w.data + Q2P_RELAY_HDR, Q2P_CAL_CHUNK);
			else if (w.len == Q2P_RELAY_HDR + 8 + Q2P_CAL_CHUNK)
				memcpy(b + off, w.data + Q2P_RELAY_HDR + 8, Q2P_CAL_CHUNK);
			else {
				printf("oqvr-ctrllink %.3f %s: reply of %zu bytes, expected %d (+8)\n", tsec(), what, w.len,
				       Q2P_RELAY_HDR + Q2P_CAL_CHUNK);
				break;
			}
		}
		if (off < Q2P_CAL_SIZE) {
			printf("oqvr-ctrllink %.3f %s calibration: read stopped at %u of %u bytes\n", tsec(),
			       hand_name(c->hand), off, Q2P_CAL_SIZE);
			rc = -1;
			continue;
		}
		for (j = 0; j < Q2P_CAL_SIZE && b[j]; j++)
			;
		for (off = j; off < Q2P_CAL_SIZE; off++)
			nz += b[off] != 0;
		q2p_put_le(len8, Q2P_CAL_SIZE, 8);
		printf("oqvr-ctrllink %.3f %s calibration: %u bytes, json %u bytes (starts '{': %s), padding non-zero %u, "
		       "crc32 blob %08x cached %08x\n", tsec(), hand_name(c->hand), Q2P_CAL_SIZE, j,
		       b[0] == '{' ? "yes" : "no", nz, crc32_update(0, b, Q2P_CAL_SIZE),
		       crc32_update(crc32_update(0, len8, 8), b, Q2P_CAL_SIZE));
		if (cal_out) {
			char path[512];
			int fd;

			snprintf(path, sizeof(path), "%s/%016llx.bin", cal_out, (unsigned long long)c->id);
			fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
			if (fd < 0 || write(fd, len8, 8) != 8 || write(fd, b, Q2P_CAL_SIZE) != Q2P_CAL_SIZE) {
				printf("oqvr-ctrllink %.3f %s calibration: writing to --cal-out failed: %s\n", tsec(),
				       hand_name(c->hand), strerror(errno));
				rc = -1;
			} else {
				printf("oqvr-ctrllink %.3f %s calibration: written to --cal-out\n", tsec(), hand_name(c->hand));
			}
			if (fd >= 0)
				close(fd);
		}
	}
	return rc;
}

/* --led-schedule: the slot layout (0xef + 0x64) and the LED timing it implies. 0, or -1 (nothing more sent). */
static int led_setup(int mcu, int ctl, int stream, uint8_t *seq)
{
	struct q2p_slot slots[4];
	struct waitreply w;
	uint8_t pkt[96];
	uint32_t period;
	int32_t delay;
	size_t n;

	q2p_default_slots(slots);
	if (q2p_led_schedule(slots, 4, Q2P_DEFAULT_SLOT_US, &period, &delay) != 0)
		return -1;
	led_want.period_us = period;
	led_want.on_us = led_on;
	led_want.delay_us = delay + led_delay_adj;
	printf("oqvr-ctrllink %.3f led schedule: 4 slots, LED frames on 1 and 3 (%u us, gain 0x%x), slot %u us -> period "
	       "%u on %u delay %d (computed %d, adjust %d)\n", tsec(), Q2P_LED_EXPOSURE_US, Q2P_LED_GAIN,
	       Q2P_DEFAULT_SLOT_US, led_want.period_us, led_want.on_us, led_want.delay_us, delay, led_delay_adj);
	n = q2p_build_nice_slots(pkt, next_seq(seq), slots, 4);
	if (send_wait(mcu, ctl, stream, pkt, n, Q2P_TYPE_STATUS, "nice slots 0xef", &w) != 0 || w.len < 4) {
		printf("oqvr-ctrllink %.3f led schedule: not configured\n", tsec());
		return -1;
	}
	printf("oqvr-ctrllink %.3f nice slots 0xef: status 0x%" PRIx64 "\n", tsec(), q2p_le(w.data, 4));
	if (q2p_le(w.data, 4) != 0)
		return -1;
	n = q2p_build_nice_commit(pkt, next_seq(seq));
	if (send_wait(mcu, ctl, stream, pkt, n, Q2P_TYPE_STATUS, "nice commit 0x64", &w) != 0 || w.len < 4)
		return -1;
	printf("oqvr-ctrllink %.3f nice commit 0x64: status 0x%" PRIx64 "\n", tsec(), q2p_le(w.data, 4));
	if (q2p_le(w.data, 4) != 0)
		return -1;
	led_ready = 1;
	return 0;
}

/* Write register 0x28 to controller @i and read it back. -1 if the kernel refused or no reply. */
static int led_send(int mcu, int ctl, int stream, int i, uint8_t *seq)
{
	struct q2p_ctrl *c = &ctrls[i];
	struct waitreply w;
	uint8_t pkt[64];
	char what[64];
	size_t n;

	led_sent_ns[i] = now_ns();
	led_resend[i] = 0;
	led_sends[i]++;
	n = q2p_build_led_config(pkt, next_seq(seq), c->id, led_want.period_us, led_want.on_us, led_want.delay_us);
	snprintf(what, sizeof(what), "%s led config reg 0x28", hand_name(c->hand));
	if (send_wait(mcu, ctl, stream, pkt, n, Q2P_TYPE_STATUS, what, &w) != 0)
		return -1;
	printf("oqvr-ctrllink %.3f %s: status 0x%" PRIx64 "\n", tsec(), what, w.len >= 4 ? q2p_le(w.data, 4) : (uint64_t)-1);
	n = q2p_build_relay(pkt, 0, next_seq(seq), c->id, Q2P_REG_LED_CONFIG);
	snprintf(what, sizeof(what), "%s led config read", hand_name(c->hand));
	if (send_wait(mcu, ctl, stream, pkt, n, Q2P_RELAY, what, &w) != 0)
		return 0;
	if (w.got_type == Q2P_RELAY && w.len >= Q2P_RELAY_HDR + 12) {
		struct q2p_ledcfg lc = q2p_ledcfg_decode(w.data + Q2P_RELAY_HDR);

		printf("oqvr-ctrllink %.3f %s: period %u on %u delay %d (%s)\n", tsec(), what, lc.period_us, lc.on_us,
		       lc.delay_us, lc.period_us == led_want.period_us && lc.on_us == led_want.on_us &&
		       lc.delay_us == led_want.delay_us ? "matches" : "differs");
	} else {
		printf("oqvr-ctrllink %.3f %s: reply type 0x%02x, %zu bytes\n", tsec(), what, w.got_type, w.len);
	}
	return 0;
}

static void hexline(const char *what, const uint8_t *d, size_t n)
{
	size_t i;

	printf("oqvr-ctrllink %.3f %s (%zu B):", tsec(), what, n);
	for (i = 0; i < n; i++)
		printf(" %02x", d[i]);
	printf("\n");
}

/* The enumeration: device list, info registers, data ready */
static int enumerate(int mcu, int ctl, int stream, uint8_t *seq)
{
	/* 0x0a (capabilities) is left out: the MCU answers its read with a 0x7d status */
	static const uint8_t regs[] = { 0x24, 0x25, 0x2f, 0x31, 0x32 };
	static const char *names[] = { "app version", "dm version", "battery info", "imu info", "imu config" };
	struct waitreply w;
	uint8_t pkt[32];
	char what[64];
	size_t n, k;
	int i, rc = 0, cnt;

	n = q2p_build_devices(pkt, next_seq(seq));
	if (send_wait(mcu, ctl, stream, pkt, n, Q2P_ITEM_DEVICES, "devices", &w) == 0 && w.len >= 5) {
		cnt = w.data[4];
		printf("oqvr-ctrllink %.3f devices: state %" PRIu64 " count %d\n", tsec(), q2p_le(w.data, 4), cnt);
		for (i = 0; i < cnt && 5 + 17 * (i + 1) <= (int)w.len; i++) {
			const uint8_t *e = w.data + 5 + 17 * i;

			printf("oqvr-ctrllink %.3f device %d: type 0x%02x hand %d aux %u conn %u\n", tsec(), i, e[9],
			       e[10], (unsigned)q2p_le(e + 12, 4), e[16]);
		}
	} else {
		rc = -1;
	}
	for (i = 0; i < MAXCTRL; i++) {
		struct q2p_ctrl *c = &ctrls[i];

		if (!c->reports)
			continue;
		for (k = 0; k < sizeof(regs); k++) {
			n = q2p_build_relay(pkt, 0, next_seq(seq), c->id, regs[k]);
			snprintf(what, sizeof(what), "%s reg 0x%02x %s", hand_name(c->hand), regs[k], names[k]);
			if (send_wait(mcu, ctl, stream, pkt, n, Q2P_RELAY, what, &w) != 0)
				rc = -1;
			else if (w.got_type == Q2P_TYPE_STATUS)
				printf("oqvr-ctrllink %.3f %s: status 0x%" PRIx64 " (no register data)\n", tsec(), what,
				       w.len >= 4 ? q2p_le(w.data, 4) : (uint64_t)-1);
			else if (w.len >= Q2P_RELAY_HDR)
				hexline(what, w.data + Q2P_RELAY_HDR, w.len - Q2P_RELAY_HDR);
			else
				rc = -1;
		}
		n = q2p_build_relay(pkt, 1, next_seq(seq), c->id, Q2P_REG_DATA_READY);
		snprintf(what, sizeof(what), "%s data ready", hand_name(c->hand));
		if (send_wait(mcu, ctl, stream, pkt, n, Q2P_TYPE_STATUS, what, &w) == 0 && w.len >= 4)
			printf("oqvr-ctrllink %.3f %s: status 0x%" PRIx64 "\n", tsec(), what, q2p_le(w.data, 4));
		else
			rc = -1;
	}
	return rc;
}

/* Send one allowed command and wait for its reply. Returns 0 and fills @w, or -1. */
static int command(int mcu, int ctl, int stream, int cmd, uint8_t seq, struct waitreply *w)
{
	static const char *names[] = { "mode", "beacon-start", "beacon-stop", "beacon-start", "beacon-stop",
				       "mcu-firmware" };
	uint8_t pkt[8];
	size_t len = q2p_build(pkt, cmd, seq);
	uint64_t deadline;

	memset(w, 0, sizeof(*w));
	w->seq = seq;
	w->type = q2p_cmd_reply[cmd];
	if (!len || write(mcu, pkt, len) != (ssize_t)len) {
		int e = errno;

		printf("oqvr-ctrllink %.3f %s: write failed: %s%s\n", tsec(), names[cmd], strerror(e),
		       e == EPERM ? " (refused by the kernel: no allowlist entry)" : "");
		return -1;
	}
	deadline = now_ns() + REPLY_MS * 1000000ull;
	while (!w->got && now_ns() < deadline) {
		struct pollfd p[2] = { { ctl, POLLIN, 0 }, { stream, POLLIN, 0 } };

		poll(p, 2, 50);
		drain_control(ctl, w);
		drain_stream(stream);
	}
	if (!w->got) {
		printf("oqvr-ctrllink %.3f %s: no reply in %d ms\n", tsec(), names[cmd], REPLY_MS);
		return -1;
	}
	if (w->type == Q2P_TYPE_STATUS || w->got_type == Q2P_TYPE_STATUS)
		printf("oqvr-ctrllink %.3f %s: status 0x%" PRIx64 "\n", tsec(), names[cmd],
		       w->len >= 4 ? q2p_le(w->data, 4) : (uint64_t)-1);
	else if (cmd == Q2P_CMD_FWVER)
		;	/* the caller prints the git commit only */
	else
		printf("oqvr-ctrllink %.3f %s: %d (0 idle, 1 device management, 2 beacon)\n", tsec(),
		       names[cmd], w->len >= 1 ? w->data[0] : -1);
	return 0;
}

static void on_prox(const uint8_t *d, size_t n)
{
	int st;

	if (n < 1)
		return;
	st = d[0] != 0;
	prox_reports++;
	if (st != prox_state) {
		prox_changes++;
		printf("oqvr-ctrllink %.3f prox %s (0x%02x)\n", tsec(), st ? "covered" : "uncovered", d[0]);
	}
	prox_state = st;
}

/*
 * Send one prox packet. The version and calibration (SET_DATA) are answered with a status; prox enable and
 * disable are not (no reply in 3 s, the sensor reports at once), so those two only need the write to succeed.
 * Returns 0, else -1.
 */
static int prox_send(int mcu, int ctl, int stream, int what, uint8_t seq)
{
	static const char *names[] = { "prox-version", "prox-cal", "prox-enable", "prox-disable" };
	struct waitreply w;
	uint8_t pkt[16];
	size_t n = q2p_build_prox(pkt, what, seq, prox_high, prox_low, prox_canc);

	if (what == Q2P_PROX_ENABLE || what == Q2P_PROX_DISABLE) {
		if (!n || write(mcu, pkt, n) != (ssize_t)n) {
			printf("oqvr-ctrllink %.3f %s: write failed: %s\n", tsec(), names[what], n ? strerror(errno) : "not built");
			return -1;
		}
		printf("oqvr-ctrllink %.3f %s: sent\n", tsec(), names[what]);
		return 0;
	}
	if (send_wait(mcu, ctl, stream, pkt, n, Q2P_TYPE_STATUS, names[what], &w) != 0)
		return -1;
	printf("oqvr-ctrllink %.3f %s: status 0x%" PRIx64 "\n", tsec(), names[what],
	       w.len >= 4 ? q2p_le(w.data, 4) : (uint64_t)-1);
	return 0;
}

static int prox_run(int mcu, int ctl, int stream, int seconds)
{
	uint64_t end;
	int rc = 0, enabled;

	printf("oqvr-ctrllink %.3f prox: version 1, cal high %u low %u canc %u\n", tsec(), prox_high, prox_low, prox_canc);
	if (prox_send(mcu, ctl, stream, Q2P_PROX_VERSION, 20) || prox_send(mcu, ctl, stream, Q2P_PROX_CAL, 21))
		rc = 1;
	enabled = prox_send(mcu, ctl, stream, Q2P_PROX_ENABLE, 22) == 0;
	if (!enabled)
		rc = 1;
	end = now_ns() + (uint64_t)seconds * 1000000000ull;
	while (!stop_req && now_ns() < end) {
		struct pollfd p[2] = { { stream, POLLIN, 0 }, { ctl, POLLIN, 0 } };

		poll(p, 2, 100);
		drain_stream(stream);
		drain_control(ctl, NULL);
	}
	/* disable even if the enable reply was lost */
	if (prox_send(mcu, ctl, stream, Q2P_PROX_DISABLE, 23))
		rc = 1;
	printf("oqvr-ctrllink total prox reports %u changes %u last %s\n", prox_reports, prox_changes,
	       prox_state < 0 ? "none" : prox_state ? "covered" : "uncovered");
	return rc;
}

static void summary(double dt, uint32_t *last_imu)
{
	int i;

	for (i = 0; i < MAXCTRL; i++) {
		struct q2p_ctrl *c = &ctrls[i];
		const uint8_t *m = c->field[1];
		double ax, ay, az;

		if (!c->reports)
			continue;
		ax = q2p_s16(m + 6) / 1024.0;
		ay = q2p_s16(m + 8) / 1024.0;
		az = q2p_s16(m + 10) / 1024.0;
		printf("oqvr-ctrllink %.3f %s summary reports %u imu %.0f Hz bad %u joined %u a %.2f %.2f %.2f |a| %.2f g "
		       "gyro %.1f %.1f %.1f dps battery %d\n", tsec(), hand_name(c->hand), c->reports,
		       (c->imu - last_imu[i]) / dt, c->bad, c->joined, ax, ay, az, sqrt(ax * ax + ay * ay + az * az),
		       q2p_s16(m + 12) / 8.192, q2p_s16(m + 14) / 8.192, q2p_s16(m + 16) / 8.192,
		       c->seen & 1 ? c->field[0][0] : -1);
		last_imu[i] = c->imu;
	}
}

/* The beacon form from BEACON_FILE; a missing or unreadable file, or another word, is the legacy form */
static int beacon_form(void)
{
	char b[32];
	ssize_t n = -1;
	int fd = open(BEACON_FILE, O_RDONLY | O_CLOEXEC), f;

	if (fd >= 0) {
		n = read(fd, b, sizeof(b));
		close(fd);
	}
	f = n > 0 ? q2p_beacon_form(b, (size_t)n) : -1;
	if (f < 0) {
		printf("oqvr-ctrllink %.3f beacon form legacy (%s %s)\n", tsec(), BEACON_FILE,
		       n > 0 ? "names no form" : "missing");
		return Q2P_BEACON_LEGACY;
	}
	printf("oqvr-ctrllink %.3f beacon form %s (%s)\n", tsec(), q2p_beacon_names[f], BEACON_FILE);
	return f;
}

/* The MCU firmware's git commit (GET_DATA 0x40): only its 12 hex characters are printed, never the rest */
static void mcu_firmware(int mcu, int ctl, int stream)
{
	struct waitreply w;
	char sha[Q2P_FWVER_SHA_LEN + 1];

	if (command(mcu, ctl, stream, Q2P_CMD_FWVER, 6, &w) != 0 || w.got_type != Q2P_ITEM_FWVER)
		return;
	if (q2p_fw_sha(w.data, w.len, sha))
		printf("oqvr-ctrllink %.3f mcu firmware git %s\n", tsec(), sha);
	else
		printf("oqvr-ctrllink %.3f mcu firmware: a %zu-byte build block without a git commit at %d\n", tsec(),
		       w.len, Q2P_FWVER_SHA_OFF);
}

/* The wireless mode after a beacon start (2 expected) or stop (0): `beacon FORM: mode N after start|stop`. 0 if as expected. */
static int beacon_check(int mcu, int ctl, int stream, int form, int start, uint8_t seq)
{
	struct waitreply w;
	int want = start ? 2 : 0, mode;

	if (command(mcu, ctl, stream, Q2P_CMD_MODE, seq, &w) != 0 || w.len < 1) {
		printf("oqvr-ctrllink %.3f beacon %s: mode unknown after %s (no reply)\n", tsec(), q2p_beacon_names[form],
		       start ? "start" : "stop");
		return -1;
	}
	mode = w.data[0];
	if (mode == want) {
		printf("oqvr-ctrllink %.3f beacon %s: mode %d after %s\n", tsec(), q2p_beacon_names[form], mode,
		       start ? "start" : "stop");
		return 0;
	}
	printf("oqvr-ctrllink %.3f beacon %s: mode %d after %s, expected %d (mismatch)\n", tsec(), q2p_beacon_names[form],
	       mode, start ? "start" : "stop", want);
	return -1;
}

int selftest(void);

int main(int argc, char **argv)
{
	int seconds = 20, i, mcu, ctl, stream, rc = 0, beacon = 0, form;
	uint32_t last_imu[MAXCTRL] = { 0 };
	struct waitreply w;
	uint64_t end, next_sum;

	for (i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--selftest"))
			return selftest();
		else if (!strcmp(argv[i], "--seconds") && i + 1 < argc)
			seconds = atoi(argv[++i]);
		else if (!strcmp(argv[i], "--quiet"))
			quiet = 1;
		else if (!strcmp(argv[i], "--raw"))
			raw = 1;
		else if (!strcmp(argv[i], "--no-enum"))
			no_enum = 1;
		else if (!strcmp(argv[i], "--cal-read"))
			cal_read = 1;
		else if (!strcmp(argv[i], "--cal-out") && i + 1 < argc)
			cal_out = argv[++i];
		else if (!strcmp(argv[i], "--led-schedule"))
			led_sched = 1;
		else if (!strcmp(argv[i], "--led-ontime") && i + 1 < argc)
			led_on = (unsigned int)atoi(argv[++i]);
		else if (!strcmp(argv[i], "--led-delay-adj") && i + 1 < argc)
			led_delay_adj = atoi(argv[++i]);
		else if (!strcmp(argv[i], "--prox-cal") && i + 1 < argc) {
			char tail;

			if (sscanf(argv[++i], "%u,%u,%u%c", &prox_high, &prox_low, &prox_canc, &tail) != 3 ||
			    prox_high > 0xffff || prox_canc > 0xffff || prox_low >= prox_high) {
				fprintf(stderr, "oqvr-ctrllink: --prox-cal HIGH,LOW,CANC: 0..65535 each, LOW < HIGH\n");
				return 2;
			}
			prox = 1;
		} else {
			fprintf(stderr, "usage: oqvr-ctrllink [--seconds 1..120] [--quiet] [--raw] [--no-enum] [--cal-read "
				"[--cal-out DIR]] [--led-schedule [--led-ontime 1..35] [--led-delay-adj -20000..20000]] | "
				"--prox-cal HIGH,LOW,CANC [--seconds 1..120] | --selftest\n");
			return 2;
		}
	}
	if (seconds < 1 || seconds > 120) {
		fprintf(stderr, "oqvr-ctrllink: --seconds must be 1..120 (given %d)\n", seconds);
		return 2;
	}
	if (led_on < 1 || led_on > 35 || led_delay_adj < -20000 || led_delay_adj > 20000 || (cal_out && !cal_read) ||
	    (prox && (cal_read || led_sched))) {
		fprintf(stderr, "oqvr-ctrllink: --led-ontime 1..35 (given %u), --led-delay-adj -20000..20000 (given %d), "
			"--cal-out needs --cal-read, not with --prox-cal\n", led_on, led_delay_adj);
		return 2;
	}
	setvbuf(stdout, NULL, _IOLBF, 0);
	signal(SIGINT, on_signal);
	signal(SIGTERM, on_signal);
	for (i = 0; i < MAXCTRL; i++)
		ctrls[i].hand = -1;
	t0_ns = now_ns();

	ctl = open(DEV_CONTROL, O_RDONLY | O_NONBLOCK);
	stream = open(DEV_STREAM, O_RDONLY | O_NONBLOCK);
	if (ctl < 0 || stream < 0) {
		printf("oqvr-ctrllink: open readers: %s\n", strerror(errno));
		return 1;
	}
	mcu = open(DEV_MCU, O_WRONLY);
	if (mcu < 0) {
		printf("oqvr-ctrllink: open %s: %s\n", DEV_MCU, strerror(errno));
		return 1;
	}
	printf("oqvr-ctrllink %.3f MCU started\n", tsec());

	if (prox) {
		rc = prox_run(mcu, ctl, stream, seconds);
		close(mcu);
		close(stream);
		close(ctl);
		printf("oqvr-ctrllink done rc %d\n", rc);
		return rc;
	}

	form = beacon_form();
	mcu_firmware(mcu, ctl, stream);
	command(mcu, ctl, stream, Q2P_CMD_MODE, 1, &w);
	if (command(mcu, ctl, stream, q2p_beacon_cmd(form, 1), 2, &w) == 0 && w.len >= 4 &&
	    q2p_le(w.data, 4) == 0)
		beacon = 1;
	else
		rc = 1;
	/* the status says nothing about the form: the mode read does (no retry with the other form) */
	if (beacon && beacon_check(mcu, ctl, stream, form, 1, 5))
		rc = 1;

	uint8_t seq = 10;

	if (beacon && (!no_enum || cal_read || led_sched)) {
		uint64_t until = now_ns() + 8000000000ull;
		int have;

		do {
			struct pollfd p[2] = { { stream, POLLIN, 0 }, { ctl, POLLIN, 0 } };

			poll(p, 2, 100);
			drain_stream(stream);
			drain_control(ctl, NULL);
			for (have = 0, i = 0; i < MAXCTRL; i++)
				have += ctrls[i].reports > 0;
		} while (have < 2 && !stop_req && now_ns() < until);
		printf("oqvr-ctrllink %.3f %d controller(s) reporting\n", tsec(), have);
		if (have && !no_enum && enumerate(mcu, ctl, stream, &seq))
			rc = 1;
		if (have && cal_read && read_calibration(mcu, ctl, stream, &seq))
			rc = 1;
	}
	if (beacon && led_sched && led_setup(mcu, ctl, stream, &seq))
		rc = 1;

	end = now_ns() + (uint64_t)seconds * 1000000000ull;
	next_sum = now_ns() + 1000000000ull;
	for (i = 0; i < MAXCTRL; i++)		/* the first summary covers its own second, not the enumeration */
		last_imu[i] = ctrls[i].imu;
	while (beacon && !stop_req && now_ns() < end) {
		struct pollfd p[2] = { { stream, POLLIN, 0 }, { ctl, POLLIN, 0 } };

		poll(p, 2, 100);
		drain_stream(stream);
		drain_control(ctl, NULL);
		if (now_ns() >= next_sum) {
			summary(1.0, last_imu);
			next_sum += 1000000000ull;
		}
		for (i = 0; led_ready && i < MAXCTRL; i++) {
			if (!ctrls[i].reports || (led_sent_ns[i] && !led_resend[i]))
				continue;
			if (led_sent_ns[i] && now_ns() - led_sent_ns[i] < 1000000000ull)
				continue;	/* at most once a second per controller */
			if (led_send(mcu, ctl, stream, i, &seq)) {
				led_ready = 0;	/* refused or unanswered: no more LED writes */
				rc = 1;
			}
		}
	}

	/* beacon stop even if the start reply was lost */
	if (command(mcu, ctl, stream, q2p_beacon_cmd(form, 0), 3, &w) != 0)
		rc = 1;
	if (beacon_check(mcu, ctl, stream, form, 0, 4))
		rc = 1;
	for (i = 0; i < MAXCTRL; i++)
		if (ctrls[i].reports)
			printf("oqvr-ctrllink total %s id-hash %04x reports %u items %u imu %u bad %u joined %u unknown %u\n",
			       hand_name(ctrls[i].hand), (unsigned)(ctrls[i].id ^ ctrls[i].id >> 16 ^
			       ctrls[i].id >> 32 ^ ctrls[i].id >> 48) & 0xffff, ctrls[i].reports,
			       ctrls[i].items, ctrls[i].imu, ctrls[i].bad, ctrls[i].joined, ctrls[i].unknown);
	for (i = 0; i < MAXCTRL; i++)
		if (ctrls[i].reports && (led_sched || ledcfg_seen[i]))
			printf("oqvr-ctrllink total %s led sends %u ledcfg reports %u mismatches %u\n", hand_name(ctrls[i].hand),
			       led_sends[i], ledcfg_seen[i], ledcfg_mismatch[i]);
	for (i = 0; i < 256; i++)
		if (other_types[i])
			printf("oqvr-ctrllink total stream type 0x%02x count %u\n", i, other_types[i]);
	close(mcu);
	close(stream);
	close(ctl);
	printf("oqvr-ctrllink done rc %d\n", rc);
	return rc;
}

/* ------------------------------------------------------------------ selftest */

static int fails;
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "selftest: %s:%d: %s\n", __FILE__, __LINE__, #x); fails++; } } while (0)

static int cb_fields[Q2P_NFIELDS];
static void count_cb(void *ctx, struct q2p_ctrl *c, int f)
{
	(void)ctx; (void)c;
	cb_fields[f]++;
}

static size_t put_hdr(uint8_t *d, uint64_t id, uint8_t hand)
{
	int i;

	memset(d, 0, Q2P_RPT_HDR);
	for (i = 0; i < 8; i++)
		d[i] = id >> (8 * i);
	d[8] = 1; d[9] = 0x14; d[10] = hand; d[11] = 8; d[12] = hand + 1;
	return Q2P_RPT_HDR;
}

int selftest(void)
{
	struct q2p_ctrl cs[2];
	uint8_t d[96], pkt[8];
	size_t n;
	int i, a, b, c;

	/* builder: only the fixed packets, only user seqs; both beacon forms byte for byte */
	CHECK(q2p_build(pkt, Q2P_CMD_MODE, 7) == 4 && pkt[0] == 0x02 && pkt[1] == 7 && pkt[2] == 1 && pkt[3] == 0xd2);
	CHECK(q2p_build(pkt, Q2P_CMD_BEACON_START, 8) == 4 && pkt[0] == 0x85 && pkt[2] == 1 && pkt[3] == 0);
	CHECK(q2p_build(pkt, Q2P_CMD_BEACON_STOP, 9) == 3 && pkt[0] == 0x86 && pkt[2] == 0);
	CHECK(q2p_build(pkt, Q2P_CMD_BEACON_START_EN, 8) == 5 && !memcmp(pkt, "\x85\x08\x02\x01\x00", 5));
	CHECK(q2p_build(pkt, Q2P_CMD_BEACON_STOP_EN, 9) == 5 && !memcmp(pkt, "\x85\x09\x02\x00\x00", 5));
	CHECK(q2p_build(pkt, Q2P_CMD_FWVER, 6) == 4 && !memcmp(pkt, "\x02\x06\x01\x40", 4));
	CHECK(q2p_beacon_cmd(Q2P_BEACON_LEGACY, 1) == Q2P_CMD_BEACON_START &&
	      q2p_beacon_cmd(Q2P_BEACON_LEGACY, 0) == Q2P_CMD_BEACON_STOP &&
	      q2p_beacon_cmd(Q2P_BEACON_ENABLE, 1) == Q2P_CMD_BEACON_START_EN &&
	      q2p_beacon_cmd(Q2P_BEACON_ENABLE, 0) == Q2P_CMD_BEACON_STOP_EN);
	CHECK(q2p_beacon_form("legacy\n", 7) == Q2P_BEACON_LEGACY && q2p_beacon_form("enable", 6) == Q2P_BEACON_ENABLE);
	CHECK(q2p_beacon_form("enabled\n", 8) < 0 && q2p_beacon_form("", 0) < 0 && q2p_beacon_form("Enable", 6) < 0 &&
	      q2p_beacon_form("enable\n\n", 8) < 0);
	{
		/* the 0x40 build block: the 12 hex characters at 84 only */
		uint8_t blk[105];
		char sha[13];

		memset(blk, 'x', sizeof(blk));
		memcpy(blk + 84, "4A1cd5eb550c", 12);
		CHECK(q2p_fw_sha(blk, sizeof(blk), sha) && !strcmp(sha, "4a1cd5eb550c"));
		CHECK(!q2p_fw_sha(blk, 95, sha) && sha[0] == 0);
		blk[90] = 'g';
		CHECK(!q2p_fw_sha(blk, sizeof(blk), sha) && sha[0] == 0);
	}
	CHECK(q2p_build(pkt, Q2P_NCMDS, 1) == 0 && q2p_build(pkt, -1, 1) == 0);
	CHECK(q2p_build(pkt, Q2P_CMD_MODE, 0) == 0 && q2p_build(pkt, Q2P_CMD_MODE, 254) == 0);
	{
		/* prox: the four packets the kernel allowlist accepts, nothing else */
		uint8_t r[16];

		CHECK(q2p_build_prox(r, Q2P_PROX_VERSION, 20, 0, 0, 0) == 5 && r[0] == 3 && r[1] == 20 && r[2] == 2 &&
		      r[3] == 0xd4 && r[4] == 1);
		CHECK(q2p_build_prox(r, Q2P_PROX_CAL, 21, 0x1234, 0x0102, 0x0a0b) == 10 && r[0] == 3 && r[2] == 7 &&
		      r[3] == 0xcd && r[4] == 0x34 && r[5] == 0x12 && r[6] == 0x02 && r[7] == 0x01 && r[8] == 0x0b &&
		      r[9] == 0x0a);
		CHECK(q2p_build_prox(r, Q2P_PROX_CAL, 21, 10, 10, 0) == 0);
		CHECK(q2p_build_prox(r, Q2P_PROX_CAL, 21, 0x10000, 1, 0) == 0);
		CHECK(q2p_build_prox(r, Q2P_PROX_CAL, 21, 10, 1, 0x10000) == 0);
		CHECK(q2p_build_prox(r, Q2P_PROX_ENABLE, 22, 0, 0, 0) == 3 && r[0] == 0xcb && r[2] == 0);
		CHECK(q2p_build_prox(r, Q2P_PROX_DISABLE, 23, 0, 0, 0) == 3 && r[0] == 0xcc && r[2] == 0);
		CHECK(q2p_build_prox(r, Q2P_NPROX, 1, 0, 0, 0) == 0 && q2p_build_prox(r, Q2P_PROX_ENABLE, 0, 0, 0, 0) == 0 &&
		      q2p_build_prox(r, Q2P_PROX_ENABLE, 254, 0, 0, 0) == 0);
		prox_state = -1;
		r[0] = 1;
		on_prox(r, 1);
		r[0] = 0;
		on_prox(r, 1);
		on_prox(r, 1);
		on_prox(r, 0);
		CHECK(prox_reports == 3 && prox_changes == 2 && prox_state == 0);
		prox_reports = prox_changes = 0;
		prox_state = -1;
	}
	{
		uint8_t r[32];

		CHECK(q2p_build_devices(r, 5) == 4 && r[0] == 2 && r[2] == 1 && r[3] == 0x7e);
		CHECK(q2p_build_relay(r, 0, 5, 0x0102030405060708ull, 0x31) == 24 && r[0] == 2 && r[2] == 21 &&
		      r[3] == 0x8f && r[4] == 8 && r[11] == 1 && r[20] == 0x60 && r[21] == 0x09 && r[22] == 0 &&
		      r[23] == 0x31);
		CHECK(q2p_build_relay(r, 1, 5, 1, 0x09) == 25 && r[0] == 3 && r[2] == 22 && r[23] == 9 && r[24] == 0);
		for (i = 0; i < 256; i++) {
			CHECK(!!q2p_build_relay(r, 0, 5, 1, i) == q2p_read_reg_ok(i));
			CHECK(!!q2p_build_relay(r, 1, 5, 1, i) == (i == 9));
		}
		CHECK(!q2p_build_relay(r, 0, 5, 0, 0x31) && !q2p_build_relay(r, 0, 0, 1, 0x31) &&
		      !q2p_build_relay(r, 0, 254, 1, 0x31) && !q2p_build_relay(r, 0, 5, 1, 0x08) &&
		      !q2p_build_relay(r, 0, 5, 1, 0x15));
	}

	/* report: IMU + buttons + split stick */
	memset(cs, 0, sizeof(cs));
	n = put_hdr(d, 0x1122334455667788ull, 1);
	d[n++] = 0x41; d[n++] = 0x82;
	for (i = 0; i < 6; i++) d[n++] = i + 1;			/* time */
	d[n++] = 0x00; d[n++] = 0x04;				/* ax 1024 */
	for (i = 0; i < 10; i++) d[n++] = 0;
	d[n++] = 0x24; d[n++] = 0x80; d[n++] = 0x05;		/* A + stick click */
	d[n++] = 0x62; d[n++] = 0x00; d[n++] = 0x10; d[n++] = 0x20; d[n++] = 0x30;
	c = q2p_report(cs, 2, d, n, count_cb, NULL);
	CHECK(c == 0 && cs[0].hand == 1 && cs[0].imu == 1 && cs[0].pend_valid);
	CHECK(q2p_s16(cs[0].field[1] + 6) == 1024 && cs[0].field[4][0] == 5);
	CHECK(!(cs[0].seen & 1u << 2));
	n = put_hdr(d, 0x1122334455667788ull, 1);
	d[n++] = 0x22; d[n++] = 0x90; d[n++] = 0x40;
	d[n++] = 0x63; d[n++] = 0x80; d[n++] = 0xff; d[n++] = 0x0f; d[n++] = 0x00;
	c = q2p_report(cs, 2, d, n, count_cb, NULL);
	CHECK(c == 0 && cs[0].joined == 1 && (cs[0].seen & 1u << 2));
	CHECK(q2p_s16(cs[0].field[2]) == 0x2010 && q2p_s16(cs[0].field[2] + 2) == 0x4030);
	q2p_triggers(cs[0].field[3], &a, &b);
	CHECK(a == 0xfff && b == 0);

	/* second controller gets its own slot; a continuation without a first part is dropped */
	n = put_hdr(d, 0x99ull, 0);
	d[n++] = 0x81; d[n++] = 0x91; memset(d + n, 0, 12); n += 12;
	d[n++] = 0x20; d[n++] = 0x80; d[n++] = 80;
	c = q2p_report(cs, 2, d, n, count_cb, NULL);
	CHECK(c == 1 && cs[1].imu == 0 && cs[1].field[0][0] == 80 && cs[1].bad == 0);

	/* the header rule gives the per-tag lengths seen on the wire */
	CHECK(q2p_item_len(0x41, 0x82) == 18 && q2p_item_len(0x81, 0x91) == 12 && q2p_item_len(0xc1, 0) == 6);
	CHECK(q2p_item_len(0x82, 0x80) == 4 && q2p_item_len(0x62, 0) == 3 && q2p_item_len(0x22, 0x90) == 1);
	CHECK(q2p_item_len(0x45, 0x80) == 2 && q2p_item_field(0x41, 0x82) == 1 && q2p_item_field(0x24, 0x88) == 0x24);
	/* unknown field: skipped, not bad */
	n = put_hdr(d, 0x99ull, 0); d[n++] = 0x3f; d[n++] = 0x80; d[n++] = 0;
	CHECK(q2p_report(cs, 2, d, n, NULL, NULL) == 1 && cs[1].unknown == 1 && cs[1].bad == 0);
	/* malformed: zero length, truncated item, split part not last, short report */
	n = put_hdr(d, 0x99ull, 0); d[n++] = 0x05; d[n++] = 0x80; d[n++] = 0;
	CHECK(q2p_report(cs, 2, d, n, NULL, NULL) == -1 && cs[1].bad == 1);
	n = put_hdr(d, 0x99ull, 0); d[n++] = 0x82; d[n++] = 0x80; d[n++] = 0;
	CHECK(q2p_report(cs, 2, d, n, NULL, NULL) == -1);
	n = put_hdr(d, 0x99ull, 0); d[n++] = 0x62; d[n++] = 0x00; d[n++] = 1; d[n++] = 2; d[n++] = 3;
	d[n++] = 0x24; d[n++] = 0x80; d[n++] = 0;
	CHECK(q2p_report(cs, 2, d, n, NULL, NULL) == -1 && !cs[1].pend_valid);
	CHECK(q2p_report(cs, 2, d, Q2P_RPT_HDR - 1, NULL, NULL) == -1);
	/* a third id with a full table */
	n = put_hdr(d, 0x55ull, 0);
	CHECK(q2p_report(cs, 2, d, n, NULL, NULL) == -1);

	{
		/* LED schedule: the default mode gives period 33332 us, delay 26498 us */
		struct q2p_slot sl[8];
		uint32_t per;
		int32_t del;
		uint8_t r[96];

		q2p_default_slots(sl);
		CHECK(q2p_led_schedule(sl, 4, Q2P_DEFAULT_SLOT_US, &per, &del) == 0 && per == 33332 && del == 26498);
		CHECK(Q2P_LED_ONTIME_US == 19);
		/* one LED slot (2 of 4): period 4 P; three of six (0, 2, 4): period 2 P, delay without a slot offset */
		memset(sl, 0, sizeof(sl));
		sl[2].caps = Q2P_CAP_CONSTELLATION;
		CHECK(q2p_led_schedule(sl, 4, 16666, &per, &del) == 0 && per == 66664 && del == 32 + 9800 + 2 * 16666);
		memset(sl, 0, sizeof(sl));
		sl[0].caps = sl[2].caps = sl[4].caps = Q2P_CAP_CONSTELLATION;
		CHECK(q2p_led_schedule(sl, 6, 11111, &per, &del) == 0 && per == 22222 && del == 9832);
		/* uneven spacing (1, 2 of 4; 0, 1 of 3 wraps unevenly), none, bad arguments: -22 */
		memset(sl, 0, sizeof(sl));
		sl[1].caps = sl[2].caps = Q2P_CAP_CONSTELLATION;
		CHECK(q2p_led_schedule(sl, 4, 16666, &per, &del) == -22);
		memset(sl, 0, sizeof(sl));
		sl[0].caps = sl[1].caps = Q2P_CAP_CONSTELLATION;
		CHECK(q2p_led_schedule(sl, 3, 16666, &per, &del) == -22);
		memset(sl, 0, sizeof(sl));
		CHECK(q2p_led_schedule(sl, 4, 16666, &per, &del) == -22);
		sl[1].caps = Q2P_CAP_CONSTELLATION;
		CHECK(q2p_led_schedule(sl, 0, 16666, &per, &del) == -22 && q2p_led_schedule(sl, 9, 16666, &per, &del) == -22 &&
		      q2p_led_schedule(sl, 4, 999, &per, &del) == -22);

		/* SET_DATA 0xef: 4 x 17 bytes, LED slots 38 us / gain 0x30 / caps 2, SLAM slots defaults */
		q2p_default_slots(sl);
		CHECK(q2p_build_nice_slots(r, 30, sl, 4) == 72 && r[0] == 3 && r[1] == 30 && r[2] == 69 && r[3] == 0xef);
		CHECK(r[4] == 1 && r[5] == 0 && r[8] == 0 && r[9] == 0 && r[12] == 0 && r[13] == 0xff && r[14] == 0xff &&
		      r[15] == 0 && r[16] == 0 && r[17] == 0xff && r[18] == 0xff && r[19] == 0 && r[20] == 0);
		CHECK(r[21] == 2 && r[38] == 3 && r[55] == 4 && r[30] == 38 && r[31] == 0 && r[32] == 0 && r[33] == 0 && r[34] == 0x30 && r[35] == 0 &&
		      r[36] == 2 && r[37] == 0 && r[70] == 2 && r[53] == 0);
		CHECK(q2p_build_nice_commit(r, 31) == 4 && r[0] == 3 && r[2] == 1 && r[3] == 0x64);
		/* refused: 0 or 5 slots, camset 1, caps other than 0 / 2 (0x8 too), exposure 37 / 12001, gain 15 / 249 */
		CHECK(!q2p_build_nice_slots(r, 30, sl, 0) && !q2p_build_nice_slots(r, 30, sl, 5) &&
		      !q2p_build_nice_slots(r, 0, sl, 4) && !q2p_build_nice_commit(r, 0));
		sl[1].camset = 1; CHECK(!q2p_build_nice_slots(r, 30, sl, 4)); sl[1].camset = 0;
		sl[1].caps = 0x4; CHECK(!q2p_build_nice_slots(r, 30, sl, 4));
		sl[1].caps = 0x8; CHECK(!q2p_build_nice_slots(r, 30, sl, 4));
		sl[1].caps = 0xa; CHECK(!q2p_build_nice_slots(r, 30, sl, 4)); sl[1].caps = 2;
		sl[1].exposure_us = 37; CHECK(!q2p_build_nice_slots(r, 30, sl, 4));
		sl[1].exposure_us = 12001; CHECK(!q2p_build_nice_slots(r, 30, sl, 4));
		sl[1].exposure_us = 0x10000; CHECK(!q2p_build_nice_slots(r, 30, sl, 4)); sl[1].exposure_us = 38;
		sl[1].gain = 15; CHECK(!q2p_build_nice_slots(r, 30, sl, 4));
		sl[1].gain = 249; CHECK(!q2p_build_nice_slots(r, 30, sl, 4)); sl[1].gain = 0x30;

		/* register 0x28 write {33332, 19, 26498}; limits */
		CHECK(q2p_build_led_config(r, 40, 0x0102030405060708ull, 33332, 19, 26498) == 36 && r[0] == 3 &&
		      r[2] == 33 && r[3] == 0x8f && r[4] == 8 && r[11] == 1 && r[20] == 0x60 && r[21] == 0x09 &&
		      r[23] == 0x28 && r[24] == 0x34 && r[25] == 0x82 && r[26] == 0 && r[27] == 0 && r[28] == 19 &&
		      r[29] == 0 && r[32] == 0x82 && r[33] == 0x67 && r[34] == 0 && r[35] == 0);
		CHECK(q2p_build_led_config(r, 40, 1, 33333, 19, -9) == 36 && r[32] == 0xf7 && r[35] == 0xff);
		CHECK(q2p_build_led_config(r, 40, 1, 16666, 35, 16665) && q2p_build_led_config(r, 40, 1, 133336, 1, -133335));
		CHECK(!q2p_build_led_config(r, 40, 0, 33332, 19, 0) && !q2p_build_led_config(r, 40, 1, 16665, 19, 0) &&
		      !q2p_build_led_config(r, 40, 1, 133337, 19, 0) && !q2p_build_led_config(r, 40, 1, 33332, 0, 0) &&
		      !q2p_build_led_config(r, 40, 1, 33332, 36, 0) && !q2p_build_led_config(r, 40, 1, 33332, 19, 33332) &&
		      !q2p_build_led_config(r, 40, 1, 33332, 19, -33332) && !q2p_build_led_config(r, 0, 1, 33332, 19, 0));
		/* register 0x28 read: no data, like the other information registers */
		CHECK(q2p_build_relay(r, 0, 41, 1, 0x28) == 24 && r[23] == 0x28 && q2p_read_reg_ok(0x28));
		CHECK(!q2p_build_relay(r, 0, 41, 1, 0x2b) && !q2p_build_relay(r, 1, 41, 1, 0x28));

		/* register 0x2b read: {offset, len <= 32}, inside 8160 bytes */
		CHECK(q2p_build_cal_read(r, 42, 1, 8128, 32) == 32 && r[0] == 2 && r[2] == 29 && r[3] == 0x8f &&
		      r[23] == 0x2b && r[24] == 0xc0 && r[25] == 0x1f && r[28] == 32 && r[29] == 0);
		CHECK(!q2p_build_cal_read(r, 42, 1, 8129, 32) && !q2p_build_cal_read(r, 42, 1, 0, 33) &&
		      !q2p_build_cal_read(r, 42, 1, 0, 0) && !q2p_build_cal_read(r, 42, 0, 0, 32) &&
		      !q2p_build_cal_read(r, 42, 1, 0xffffffe0u, 32));

		/* report field 11 (tag 0x8b flags 0x81): decoded, a mismatch asks for a re-send */
		CHECK(q2p_item_field(0x8b, 0x81) == Q2P_FIELD_LEDCFG && q2p_item_len(0x8b, 0x81) == 12);
		memset(ctrls, 0, sizeof(ctrls));
		memset(led_resend, 0, sizeof(led_resend));
		led_ready = 1;
		led_want.period_us = 33332; led_want.on_us = 19; led_want.delay_us = 26498;
		n = put_hdr(d, 0x77ull, 0);
		d[n++] = 0x8b; d[n++] = 0x81;
		q2p_put_le(d + n, 33332, 4); q2p_put_le(d + n + 4, 19, 4); q2p_put_le(d + n + 8, 26498, 4); n += 12;
		quiet = 1;
		CHECK(q2p_report(ctrls, MAXCTRL, d, n, on_field, NULL) == 0 && ctrls[0].unknown == 0 &&
		      ledcfg_seen[0] == 1 && ledcfg_mismatch[0] == 0 && !led_resend[0]);
		q2p_put_le(d + n - 4, (uint32_t)-9, 4);
		CHECK(q2p_report(ctrls, MAXCTRL, d, n, on_field, NULL) == 0 && ledcfg_mismatch[0] == 1 && led_resend[0] &&
		      q2p_ledcfg_decode(ctrls[0].field[Q2P_FIELD_LEDCFG]).delay_us == -9);
		quiet = 0;
		led_ready = 0;
		memset(ctrls, 0, sizeof(ctrls));
		memset(led_resend, 0, sizeof(led_resend));
		ledcfg_seen[0] = ledcfg_mismatch[0] = 0;
		/* fields 7..10 stay unknown */
		n = put_hdr(d, 0x77ull, 0); d[n++] = 0x27; d[n++] = 0x80; d[n++] = 0;
		CHECK(q2p_report(ctrls, MAXCTRL, d, n, NULL, NULL) == 0 && ctrls[0].unknown == 1 && ctrls[0].bad == 0);
		memset(ctrls, 0, sizeof(ctrls));
	}
	{
		uint8_t sq = 252;

		CHECK(next_seq(&sq) == 252 && next_seq(&sq) == 253 && next_seq(&sq) == 10 && next_seq(&sq) == 11);
		sq = 0;
		CHECK(next_seq(&sq) == 10);
		CHECK(crc32_update(0, (const uint8_t *)"123456789", 9) == 0xcbf43926u);
		CHECK(crc32_update(crc32_update(0, (const uint8_t *)"1234", 4), (const uint8_t *)"56789", 5) == 0xcbf43926u);
	}

	if (fails)
		fprintf(stderr, "oqvr-ctrllink selftest FAIL (%d)\n", fails);
	else
		printf("oqvr-ctrllink selftest PASS\n");
	return fails ? 1 : 0;
}
