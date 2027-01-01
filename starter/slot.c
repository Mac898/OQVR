// SPDX-License-Identifier: GPL-3.0-or-later
// Reads the parts of a system image (layout: tools/system-image.py), from a partition or a file in RAM. Every part is
// checked against the sha256 in the manifest. The manifest's signature is the installer's to check: nothing on an unlocked
// headset checks this program, so a check here would protect nothing.
#include "starter.h"
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define BLOCK 4096
#define MANIFEST_MAX (60 << 10)
#define PARTS_AT (1 << 20)

static bool pread_all(int fd, void *p, size_t n, uint64_t at)
{
	uint8_t *c = p;
	ssize_t r;

	while (n && (r = pread(fd, c, n, at)) > 0)
		c += r, n -= r, at += r;
	return !n;
}

// --- as much JSON as the manifest has: objects, arrays, strings without escapes, whole numbers
static const char *space(const char *s) { while (*s && strchr(" \t\r\n", *s)) s++; return s; }

static const char *skip(const char *s, int depth)
{
	s = space(s);
	if (depth > 8)
		return NULL;
	if (*s == '"') {
		for (s++; *s && *s != '"'; s++)
			if (*s == '\\')
				return NULL;
		return *s ? s + 1 : NULL;
	}
	if (*s == '{' || *s == '[') {
		char close = *s == '{' ? '}' : ']';

		s = space(s + 1);
		while (*s != close) {
			if (close == '}') {
				if (*s != '"' || !(s = skip(s, depth + 1)) || *(s = space(s)) != ':')
					return NULL;
				s++;
			}
			if (!(s = skip(s, depth + 1)))
				return NULL;
			s = space(s);
			if (*s == ',')
				s = space(s + 1);
			else if (*s != close)
				return NULL;
		}
		return s + 1;
	}
	if (!*s || !strchr("-0123456789tfn", *s))
		return NULL;
	while (*s && strchr("-+.0123456789abcdefghijklmnopqrstuvwxyzE", *s))
		s++;
	return s;
}

// The value of KEY in the object at S (whose shape skip() has checked).
static const char *member(const char *s, const char *key)
{
	size_t k = strlen(key);

	s = space(s);
	if (*s != '{')
		return NULL;
	for (s = space(s + 1); *s == '"'; ) {
		bool hit = !strncmp(s + 1, key, k) && s[k + 1] == '"';

		s = space(space(skip(s, 0)) + 1);
		if (hit)
			return s;
		s = space(skip(s, 0));
		s = *s == ',' ? space(s + 1) : s;
	}
	return NULL;
}

static bool text(const char *obj, const char *key, char *out, size_t n)
{
	const char *v = member(obj, key), *e = v && *v == '"' ? strchr(v + 1, '"') : NULL;

	if (!e || (size_t)(e - v - 1) >= n)
		return false;
	memcpy(out, v + 1, e - v - 1);
	out[e - v - 1] = 0;
	return true;
}

static bool number(const char *obj, const char *key, uint64_t *out)
{
	const char *v = member(obj, key);
	char *e;

	if (!v || *v < '0' || *v > '9')
		return false;
	*out = strtoull(v, &e, 10);
	return e - v < 16 && !strchr(".eE", *e);
}

const char *system_open(int fd, uint64_t size, struct system *s)
{
	uint8_t h[80];
	uint32_t n;
	uint64_t v;
	char t[32];
	const char *m, *end;

	*s = (struct system){ .fd = fd };
	if (fd < 0 || !pread_all(fd, h, sizeof h, 0))
		return "the system cannot be read";
	if (memcmp(h, "OQVRSYS1", 8))
		return "no system there";
	n = h[8] | h[9] << 8 | h[10] << 16 | (uint32_t)h[11] << 24;
	if (!n || n > MANIFEST_MAX || !(s->manifest.p = malloc(n + 1)))
		return "the system's header is damaged";
	s->manifest.n = n;
	if (!pread_all(fd, s->manifest.p, n, BLOCK))
		return "the system's manifest cannot be read";
	s->manifest.p[n] = 0;
	m = (char *)s->manifest.p;
	end = strlen(m) == n ? skip(m, 0) : NULL;
	if (!end || *space(end) || !text(m, "format", t, sizeof t) || strcmp(t, "oqvr-system") ||
	    !number(m, "format_version", &v) || v != 1)
		return "the system's manifest is damaged, or newer than this starter";
	if (!text(m, "model", t, sizeof t) || strcmp(t, "hollywood"))
		return "the system is for another headset";
	if (!number(m, "size", &s->size) || s->size > size)
		return "the system is larger than its place";
	if (!text(m, "version", s->version, sizeof s->version) || !text(m, "release", s->release, sizeof s->release))
		return "the system names no version";
	return NULL;
}

const char *system_part(struct system *s, const char *role, size_t max, struct buf *out)
{
	const char *p = member((char *)s->manifest.p, "parts"), *hit = NULL;
	char r[16], want[65], got[65];
	uint64_t at, len;

	*out = (struct buf){ 0 };
	if (!p || *p != '[')
		return "the system's manifest lists no parts";
	for (p = space(p + 1); *p == '{'; p = space(skip(p, 0)), p = *p == ',' ? space(p + 1) : p)
		if (text(p, "role", r, sizeof r) && !strcmp(r, role)) {
			if (hit)
				return "the system has a part twice";
			hit = p;
		}
	if (!hit || !number(hit, "offset", &at) || !number(hit, "length", &len) || !text(hit, "sha256", want, 65))
		return "the system lacks a part";
	if (!len || len > max || at < PARTS_AT || at > s->size || len > s->size - at)
		return "a part of the system is too large or out of place";
	out->p = malloc(len + 1);
	out->n = len;
	if (out->p && pread_all(s->fd, out->p, len, at)) {
		sha256_hex(out->p, len, got);
		if (!strcmp(want, got))
			return NULL;
	}
	free(out->p);
	*out = (struct buf){ 0 };
	return "a part of the system is damaged";
}
