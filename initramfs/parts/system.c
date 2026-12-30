// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * A system image in one of our own partitions (layout: tools/system-image.py): where its root image is and which
 * sha256 it must have. Reading the image and comparing the sum is the caller's. The manifest's signature is the
 * installer's to check: nothing on an unlocked headset checks this program, so a check here would protect nothing.
 */
#include "parts.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MANIFEST_MAX	(60u << 10)
#define PARTS_AT	MIB

/* ---- as much JSON as the manifest has: objects, arrays, strings without escapes, whole numbers ---- */
static const char *space(const char *s)
{
	return s + strspn(s, " \t\r\n");
}

/* The end of the value at S, NULL if it has another shape */
static const char *skip(const char *s, int depth)
{
	char close;

	s = space(s);
	if (depth > 8)
		return NULL;
	if (*s == '"') {
		s += 1 + strcspn(s + 1, "\"\\");
		return *s == '"' ? s + 1 : NULL;
	}
	if (*s != '{' && *s != '[') {
		size_t n = strspn(s, "-+.0123456789abcdefghijklmnopqrstuvwxyzE");

		return n ? s + n : NULL;
	}
	close = *s == '{' ? '}' : ']';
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

/* The value of KEY in the object at S, whose shape skip() has checked */
static const char *member(const char *s, const char *key)
{
	size_t k = strlen(key);

	s = space(s);
	if (*s != '{')
		return NULL;
	for (s = space(s + 1); *s == '"'; s = *s == ',' ? space(s + 1) : s) {
		bool hit = !strncmp(s + 1, key, k) && s[k + 1] == '"';

		s = space(space(skip(s, 0)) + 1);
		if (hit)
			return s;
		s = space(skip(s, 0));
	}
	return NULL;
}

/* A string of the characters that a version, a release, a sum or a role has */
static bool text(const char *obj, const char *key, char *out, size_t n)
{
	const char *v = member(obj, key);
	size_t k = v && *v == '"' ? strspn(v + 1, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789._-") : 0;

	if (!k || k >= n || v[k + 1] != '"')
		return false;
	memcpy(out, v + 1, k);
	out[k] = 0;
	return true;
}

static bool number(const char *obj, const char *key, uint64_t *out)
{
	const char *v = member(obj, key);
	size_t k = v ? strspn(v, "0123456789") : 0;

	if (!k || k > 15 || strchr(".eE", v[k]))
		return false;
	*out = strtoull(v, NULL, 10);
	return true;
}

static bool show(const struct dev *d, const char *m)
{
	const char *end = skip(m, 0), *p, *hit = NULL;
	char format[32], model[32], version[32], release[65], role[32], sum[65], type[32];
	uint64_t v, size, at, len;

	if (!end || *space(end) || !text(m, "format", format, sizeof(format)) || strcmp(format, "oqvr-system") ||
	    !number(m, "format_version", &v) || v != 1)
		return no("the system's manifest is damaged, or newer than this program");
	if (!text(m, "model", model, sizeof(model)) || strcmp(model, "hollywood"))
		return no("the system is for another headset");
	if (!text(m, "version", version, sizeof(version)) || !text(m, "release", release, sizeof(release)) ||
	    !number(m, "size", &size) || !(p = member(m, "parts")) || *p != '[')
		return no("the system's manifest is damaged");
	if (size > d->size)
		return no("the system has %llu bytes, its partition %llu", (unsigned long long)size, (unsigned long long)d->size);
	for (p = space(p + 1); *p == '{'; p = space(skip(p, 0)), p = *p == ',' ? space(p + 1) : p)
		if (text(p, "role", role, sizeof(role)) && !strcmp(role, "rootfs")) {
			if (hit)
				return no("the system has two root images");
			hit = p;
		}
	if (!hit || !number(hit, "offset", &at) || !number(hit, "length", &len) || !text(hit, "sha256", sum, sizeof(sum)) ||
	    strspn(sum, "0123456789abcdef") != 64 || !text(hit, "fs_type", type, sizeof(type)) || strcmp(type, "squashfs"))
		return no("the system has no root image that this program knows");
	if (!len || at % BLOCK || at < PARTS_AT || at > size || len > size - at)
		return no("the system's root image is out of place");
	printf("system %s %llu %llu %s %s %s\n", d->node, (unsigned long long)at, (unsigned long long)len, sum, version, release);
	return true;
}

bool system_show(const char *part)
{
	uint8_t head[BLOCK];
	struct dev d;
	uint32_t n;
	char *m;
	bool ok;

	if (!dev_open(&d, part))
		return false;
	ok = dev_read(&d, 0, head, sizeof(head));
	n = le32(head + 8);
	if (ok && memcmp(head, "OQVRSYS1", 8))
		ok = no("there is no system in it");
	else if (ok && (!n || n > MANIFEST_MAX))
		ok = no("the system's header is damaged");
	if (ok) {
		m = xalloc(n + 1);
		ok = dev_read(&d, BLOCK, m, n) && (strlen(m) == n || no("the system's manifest is damaged")) && show(&d, m);
		free(m);
	}
	dev_close(&d);
	return ok;
}
