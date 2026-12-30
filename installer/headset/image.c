// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * Signed systems in the two system partitions. The image's layout is described in tools/system-image.py; this is the
 * same check, on the headset. A second signature is ignored, as described there. A partition holds the image as it is, and in the image's empty 64 KiB the notes, one
 * block each, so that one can be added without touching another:
 *
 *   64 KiB  written: by slot_write, with a number higher than the other system's
 *   68 KiB  tried:   by the first stage of the started system, at once
 *   72 KiB  good:    by the started system, once it is up
 *
 * A note is "OQVRNOTE", its kind (1 to 3), the number, the sha256 of the manifest it belongs to, and the CRC32 of
 * these 48 bytes; zeros up to the block's end. Half a note, or one of another system, counts as none.
 *
 * Writing: the header's block is cleared first and written last. Without it a partition holds no system, so a cut at
 * any point leaves an empty partition and the other system as it was.
 */
#define _GNU_SOURCE
#include "store.h"
#include "tweetnacl.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>
#include <unistd.h>

#define MODEL		"hollywood"
#define MANIFEST_MAX	(60u << 10)
#define SIG_AT		16
#define SIG_LEN		64
#define NOTES_AT	(64u << 10)
#define SECOND_AT	(128u << 10)
#define SECOND_LEN	(32u << 10)
#define HEAD_BLOCKS	(HEAD / BLOCK)
enum { N_WRITTEN = 1, N_TRIED, N_GOOD };

static uint8_t key[32];

/* tweetnacl.c wants it for making keys, which this program does not do */
void randombytes(unsigned char *p, unsigned long long n);
void randombytes(unsigned char *p, unsigned long long n)
{
	if (getrandom(p, n, 0) != (ssize_t)n)
		die("no random numbers: %s", strerror(errno));
}

/* An Ed25519 public key as openssl writes it (PEM) */
void key_read(const char *path)
{
	static const uint8_t prefix[12] = {0x30, 0x2a, 0x30, 0x05, 0x06, 0x03, 0x2b, 0x65, 0x70, 0x03, 0x21, 0x00};
	static const char abc[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	char text[512] = "", *p;
	uint8_t der[48];
	uint32_t bits = 0;
	size_t n = 0;
	int have = 0, fd = open(path, O_RDONLY | O_CLOEXEC);
	ssize_t r = fd < 0 ? -1 : read(fd, text, sizeof(text) - 1);

	if (r < 0)
		die("the key %s cannot be read: %s", path, strerror(errno));
	close(fd);
	p = strstr(text, "-----BEGIN PUBLIC KEY-----");
	for (p = p ? p + 26 : text + r; *p && *p != '-' && *p != '='; p++) {
		const char *at = strchr(abc, *p);

		if (!at)
			continue;
		bits = bits << 6 | (uint32_t)(at - abc);
		have += 6;
		if (have >= 8 && n < sizeof(der)) {
			have -= 8;
			der[n++] = (uint8_t)(bits >> have);
		}
	}
	if (n != 44 || memcmp(der, prefix, sizeof(prefix)))
		die("%s is not an Ed25519 public key", path);
	memcpy(key, der + 12, 32);
}

static bool signature_ok(const uint8_t *head, uint32_t n)
{
	uint8_t *sm = xmalloc(n + SIG_LEN), *m = xmalloc(n + SIG_LEN);
	unsigned long long got;
	bool ok;

	memcpy(sm, head + SIG_AT, SIG_LEN);
	memcpy(sm + SIG_LEN, head + BLOCK, n);
	ok = !crypto_sign_open(m, &got, sm, n + SIG_LEN, key) && got == n;
	free(sm);
	free(m);
	return ok;
}

/* ---- the manifest: as much JSON as system-image.py writes. It is read only after its signature was found right ---- */
struct js {
	const char *p, *end;
	bool bad;
};

static char js_peek(struct js *j)
{
	while (j->p < j->end && strchr(" \t\r\n", *j->p) && *j->p)
		j->p++;
	return j->p < j->end ? *j->p : 0;
}

static bool js_take(struct js *j, char c)
{
	if (js_peek(j) != c)
		return false;
	j->p++;
	return true;
}

static void js_need(struct js *j, char c)
{
	if (!js_take(j, c))
		j->bad = true;
}

/* No escapes: nothing in a manifest needs one */
static void js_string(struct js *j, char *out, size_t max)
{
	size_t n = 0;

	js_need(j, '"');
	while (!j->bad && j->p < j->end && *j->p != '"') {
		if (*j->p == '\\' || *j->p < ' ' || (out && n + 1 >= max)) {
			j->bad = true;
			break;
		}
		if (out)
			out[n++] = *j->p;
		j->p++;
	}
	js_need(j, '"');
	if (out)
		out[j->bad ? 0 : n] = 0;
}

static uint64_t js_number(struct js *j)
{
	uint64_t v = 0;
	int n = 0;

	js_peek(j);
	for (; j->p < j->end && *j->p >= '0' && *j->p <= '9'; j->p++, n++)
		v = v * 10 + (uint64_t)(*j->p - '0');
	if (!n || n > 15 || (j->p < j->end && strchr(".eE", *j->p)))
		j->bad = true;
	return v;
}

/* A value nothing here uses */
static void js_skip(struct js *j, int depth)
{
	char c = js_peek(j);

	if (depth > 8)
		j->bad = true;
	if (j->bad)
		return;
	if (c == '"') {
		js_string(j, NULL, 0);
	} else if (c == '{' || c == '[') {
		char close = c == '{' ? '}' : ']';

		j->p++;
		if (js_take(j, close))
			return;
		do {
			if (c == '{') {
				js_string(j, NULL, 0);
				js_need(j, ':');
			}
			js_skip(j, depth + 1);
		} while (!j->bad && js_take(j, ','));
		js_need(j, close);
	} else {
		const char *from = j->p;

		while (j->p < j->end && *j->p && strchr("+-.0123456789abcdefghijklmnopqrstuvwxyzE", *j->p))
			j->p++;
		if (j->p == from)
			j->bad = true;
	}
}

static void part_parse(struct js *j, struct image *im)
{
	char k[32];
	int seen = 0;

	if (im->n == MAX_PARTS)
		j->bad = true;
	js_need(j, '{');
	do {
		if (j->bad)
			return;
		js_string(j, k, sizeof(k));
		js_need(j, ':');
		if (!strcmp(k, "name"))
			seen |= 1, js_string(j, im->p[im->n].name, sizeof(im->p[0].name));
		else if (!strcmp(k, "role"))
			seen |= 2, js_string(j, im->p[im->n].role, sizeof(im->p[0].role));
		else if (!strcmp(k, "sha256"))
			seen |= 4, js_string(j, im->p[im->n].sha, sizeof(im->p[0].sha));
		else if (!strcmp(k, "offset"))
			seen |= 8, im->p[im->n].off = js_number(j);
		else if (!strcmp(k, "length"))
			seen |= 16, im->p[im->n].len = js_number(j);
		else
			js_skip(j, 0);
	} while (js_take(j, ','));
	js_need(j, '}');
	if (seen != 31)
		j->bad = true;
	im->n++;
}

static bool only(const char *s, const char *set)
{
	return *s && s[strspn(s, set)] == 0;
}

#define BAD(...) do { snprintf(why, 128, __VA_ARGS__); return false; } while (0)

/* head: the first HEAD bytes. notes: the 64 KiB for the notes may be filled */
static bool head_check(const uint8_t *head, struct image *im, bool notes, char why[128])
{
	static const char *const roles[] = {"kernel", "dtb", "initramfs", "loaders", "rootfs"};
	char k[32], format[32] = "", model[32] = "";
	uint32_t n = le32(head + 8), second = le32(head + SECOND_AT + 4);
	uint64_t end = HEAD, fv = 0;
	struct sha256 s;
	struct js j;

	memset(im, 0, sizeof(*im));
	if (memcmp(head, "OQVRSYS1", 8))
		BAD("not a system image");
	if (!n || n > MANIFEST_MAX)
		BAD("damaged: the header is incomplete");
	if (!signature_ok(head, n))
		BAD("the signature does not fit: damaged, or not signed with the release key");
	if (!all_zero(head + 12, SIG_AT - 12) || !all_zero(head + SIG_AT + SIG_LEN, BLOCK - SIG_AT - SIG_LEN) ||
	    !all_zero(head + BLOCK + n, NOTES_AT - BLOCK - n) ||
	    (!notes && !all_zero(head + NOTES_AT, SECOND_AT - NOTES_AT)) ||
	    !all_zero(head + SECOND_AT + SECOND_LEN, HEAD - SECOND_AT - SECOND_LEN))
		BAD("damaged: data outside the signature");
	if (!le32(head + SECOND_AT) != !second || second > SECOND_LEN - 8 ||
	    !all_zero(head + SECOND_AT + 8 + second, SECOND_LEN - 8 - second))
		BAD("damaged: the second signature does not fit its place");
	im->manifest = n;
	sha256_init(&s);
	sha256_add(&s, head + BLOCK, n);
	sha256_hex(&s, im->id);

	j = (struct js){(const char *)head + BLOCK, (const char *)head + BLOCK + n, false};
	js_need(&j, '{');
	do {
		if (j.bad)
			break;
		js_string(&j, k, sizeof(k));
		js_need(&j, ':');
		if (!strcmp(k, "format"))
			js_string(&j, format, sizeof(format));
		else if (!strcmp(k, "format_version"))
			fv = js_number(&j);
		else if (!strcmp(k, "model"))
			js_string(&j, model, sizeof(model));
		else if (!strcmp(k, "version"))
			js_string(&j, im->version, sizeof(im->version));
		else if (!strcmp(k, "release"))
			js_string(&j, im->release, sizeof(im->release));
		else if (!strcmp(k, "size"))
			im->size = js_number(&j);
		else if (!strcmp(k, "parts") && !im->n) {
			js_need(&j, '[');
			do
				part_parse(&j, im);
			while (!j.bad && js_take(&j, ','));
			js_need(&j, ']');
		} else
			js_skip(&j, 0);
	} while (js_take(&j, ','));
	js_need(&j, '}');
	if (j.bad || js_peek(&j) || j.p != j.end)
		BAD("malformed manifest");
	if (strcmp(format, "oqvr-system") || fv != 1)
		BAD("made for a newer installer");
	if (strcmp(model, MODEL))
		BAD("made for another headset (%s, not %s)", model, MODEL);
	if (!only(im->version, "0123456789.-pre") || !only(im->release, "0123456789abcdef"))
		BAD("the version has another shape");
	for (int i = 0; i < im->n; i++) {
		if (!only(im->p[i].name, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_.+-/") ||
		    strlen(im->p[i].sha) != 64 || !im->p[i].len || im->p[i].off % BLOCK || im->p[i].off < end ||
		    im->p[i].off >= end + BLOCK || im->p[i].len > GIB)
			BAD("part %d is out of place", i + 1);
		end = im->p[i].off + im->p[i].len;
	}
	if ((end + BLOCK - 1) / BLOCK * BLOCK != im->size)
		BAD("the parts end at %llu, the file at %llu", U(end), U(im->size));
	for (size_t r = 0; r < sizeof(roles) / sizeof(roles[0]); r++) {
		int c = 0;

		for (int i = 0; i < im->n; i++)
			c += !strcmp(im->p[i].role, roles[r]);
		if (c != 1)
			BAD("%d parts of the role %s, not one", c, roles[r]);
	}
	return true;
}

/* ---- notes ---- */
static void note_make(uint8_t b[BLOCK], int kind, uint32_t seq, const char *id)
{
	unsigned v;

	memset(b, 0, BLOCK);
	memcpy(b, "OQVRNOTE", 8);
	put32(b + 8, (uint32_t)kind);
	put32(b + 12, seq);
	for (int i = 0; i < 32; i++) {
		sscanf(id + 2 * i, "%2x", &v);
		b[16 + i] = (uint8_t)v;
	}
	put32(b + 48, crc32_of(b, 48));
}

static bool note_has(const uint8_t *head, int kind, uint32_t seq, const char *id)
{
	uint8_t want[BLOCK];

	note_make(want, kind, seq, id);
	return !memcmp(head + NOTES_AT + (uint32_t)(kind - 1) * BLOCK, want, BLOCK);
}

static void slot_read(const struct unit *u, struct slot *s)
{
	uint8_t *head = xmalloc(HEAD);

	unit_read(u, s->at.start, head, HEAD_BLOCKS);
	s->valid = s->tried = s->good = false;
	s->bad[0] = 0;
	s->seq = le32(head + NOTES_AT + 12);
	if (all_zero(head, 8))
		snprintf(s->bad, sizeof(s->bad), "empty");
	else if (head_check(head, &s->im, true, s->bad)) {
		if (s->im.size > s->at.count * BLOCK)
			snprintf(s->bad, sizeof(s->bad), "larger than the partition");
		else if (!note_has(head, N_WRITTEN, s->seq, s->im.id))
			snprintf(s->bad, sizeof(s->bad), "damaged: not written by this installer");
		else {
			s->valid = true;
			s->tried = note_has(head, N_TRIED, s->seq, s->im.id);
			s->good = s->tried && note_has(head, N_GOOD, s->seq, s->im.id);
		}
	}
	free(head);
}

void slots_read(const struct unit *u, const struct table *t, struct slot s[2])
{
	if (!t->p[P_SYS1].count)
		die("no system partitions: the storage was not divided yet");
	for (int i = 0; i < 2; i++) {
		s[i].at = t->p[P_SYS1 + i];
		slot_read(u, &s[i]);
	}
}

bool slot_sums(const struct unit *u, struct slot *s)
{
	char sha[65];

	for (int i = 0; s->valid && i < s->im.n; i++) {
		unit_sum(u, s->at.start + s->im.p[i].off / BLOCK, s->im.p[i].len, sha);
		if (strcmp(sha, s->im.p[i].sha)) {
			snprintf(s->bad, sizeof(s->bad), "damaged: %.100s", s->im.p[i].name);
			s->valid = false;
		}
	}
	return s->valid;
}

/* ---- which one to start, which one to write ---- */
/* A newer system that was never tried goes first, then the newest good one. Tried and not good: only when asked for */
int slot_pick(const struct unit *u, struct slot s[2], bool other)
{
	int first = -1, order[2], n = 0;

	for (int i = 0; i < 2; i++)
		if (s[i].valid && (s[i].good || !s[i].tried))
			order[n++] = i;
	if (n == 2) {
		int newer = s[1].seq > s[0].seq;

		/* an untried one that is older than a good one was passed over once: it stays behind */
		order[0] = newer;
		order[1] = !newer;
	}
	for (int i = 0; i < n && first < 0; i++)
		if (slot_sums(u, &s[order[i]]))
			first = order[i];
	if (!other)
		return first;
	if (first >= 0)
		return slot_sums(u, &s[!first]) ? !first : first;
	first = s[1].valid && (!s[0].valid || s[1].seq > s[0].seq);
	return slot_sums(u, &s[first]) ? first : slot_sums(u, &s[!first]) ? !first : -1;
}

/* Never the running system, and never the only one known to be good */
static int slot_spare(const struct slot s[2], int running)
{
	int best = -1;

	for (int i = 0; i < 2; i++)
		if (s[i].valid && s[i].good && (best < 0 || s[i].seq > s[best].seq))
			best = i;
	if (running >= 0) {
		if (best == !running && !s[running].good)
			die("the running system is not marked good yet, and the other one is the only good one");
		return !running;
	}
	if (best >= 0)
		return !best;
	for (int i = 0; i < 2; i++)
		if (!s[i].valid)
			return i;
	if (s[0].tried != s[1].tried)
		return s[1].tried;
	return s[1].seq < s[0].seq;
}

/* ---- writing ---- */
static void same_on_storage(const struct unit *u, uint64_t block, const uint8_t *want, uint64_t count)
{
	uint8_t *b = xmalloc(count * BLOCK);

	unit_flush(u);
	unit_read(u, block, b, count);
	if (memcmp(b, want, count * BLOCK))
		die("unit %d reads back other than written, near block %llu: write the system again", u->no, U(block));
	free(b);
}

/* stdin: a system image. Everything the signature covers in the head is checked before the first write */
void slot_write(const struct unit *u, const struct table *t, int running)
{
	struct slot *s = xmalloc(2 * sizeof(*s)), *to;
	struct image *im = xmalloc(sizeof(*im));
	uint8_t *head = xmalloc(HEAD), *b = xmalloc(HEAD);
	uint64_t at, left;
	uint32_t seq = 0;
	char why[128], extra;

	slots_read(u, t, s);
	if (running >= 0 && !s[running].valid)
		die("system %d cannot be the running one: %s", running + 1, s[running].bad);
	if (in_read(head, HEAD) != HEAD)
		die("not a system image: too short");
	if (!head_check(head, im, false, why))
		die("%s", why);
	to = &s[slot_spare(s, running)];
	if (im->size > to->at.count * BLOCK)
		die("the image has %llu bytes, the partition %llu", U(im->size), U(to->at.count * BLOCK));
	for (int i = 0; i < 2; i++)
		if (s[i].valid && s[i].seq > seq)
			seq = s[i].seq;
	if (seq == UINT32_MAX)
		die("no higher number is left for this system");
	seq++;

	unit_zero(u, to->at.start, 1);
	unit_zero(u, to->at.start + 1, HEAD_BLOCKS - 1);
	for (at = HEAD, left = im->size - HEAD; left;) {
		size_t k = left < HEAD ? (size_t)left : HEAD;

		if (in_read(b, k) != k)
			die("the image is incomplete: it ends before %llu bytes. Write the system again", U(im->size));
		unit_write(u, to->at.start + at / BLOCK, b, k / BLOCK);
		at += k;
		left -= k;
	}
	if (in_read(&extra, 1))
		die("data after the image's end");
	unit_flush(u);
	/* From the storage: every part against the manifest, and the rest of each part's last block */
	for (int i = 0; i < im->n; i++) {
		uint64_t end = im->p[i].off + im->p[i].len;
		char sha[65];

		unit_sum(u, to->at.start + im->p[i].off / BLOCK, im->p[i].len, sha);
		if (strcmp(sha, im->p[i].sha))
			die("damaged: %s. Write the system again", im->p[i].name);
		if (end % BLOCK) {
			unit_read(u, to->at.start + end / BLOCK, b, 1);
			if (!all_zero(b + end % BLOCK, BLOCK - end % BLOCK))
				die("damaged: data after %s", im->p[i].name);
		}
	}
	note_make(head + NOTES_AT, N_WRITTEN, seq, im->id);
	unit_write(u, to->at.start + 1, head + BLOCK, HEAD_BLOCKS - 1);
	same_on_storage(u, to->at.start + 1, head + BLOCK, HEAD_BLOCKS - 1);
	unit_write(u, to->at.start, head, 1);
	same_on_storage(u, to->at.start, head, 1);
	slot_read(u, to);
	if (!to->valid)
		die("the written system cannot be read: %s", to->bad);
	say("system %d version %s number %u", (int)(to - s) + 1, im->version, seq);
	free(b);
	free(head);
	free(im);
	free(s);
}

void slot_mark(const struct unit *u, struct slot *s, bool good)
{
	uint8_t b[BLOCK];
	int kind = good ? N_GOOD : N_TRIED;

	if (!s->valid)
		die("no system there: %s", s->bad);
	if (good && !s->tried)
		die("a system that was not tried cannot be good");
	if (good ? s->good : s->tried)
		return;
	note_make(b, kind, s->seq, s->im.id);
	unit_write(u, s->at.start + NOTES_AT / BLOCK + (uint32_t)(kind - 1), b, 1);
	same_on_storage(u, s->at.start + NOTES_AT / BLOCK + (uint32_t)(kind - 1), b, 1);
}
