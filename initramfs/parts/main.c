// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * oqvr-parts: reads the headset's own firmware and calibration from Android's partitions, and finds the root image in a
 * partition of ours. It runs in stage 1 (oqvr-init-bringup).
 *
 *   oqvr-parts files OUT     into the empty directory OUT, in RAM: firmware/NAME (NAME: the path under the kernel's
 *                            firmware directory) and persist/PATH, the files apk/collect.sh finds in Android
 *   oqvr-parts system NAME   prints `system NODE OFFSET LENGTH SHA256 VERSION RELEASE`: the root image in partition NAME
 *
 * Nothing is written to storage. Nothing is mounted, no device is mapped and no journal is replayed: the partitions are
 * opened for reading only (dev.c) and their filesystems are read here (ext4.c, fat.c). The kernel refuses a write
 * through such a descriptor, and the storage driver refuses it again. Output goes to OUT only, which must be in RAM.
 *
 * What is read, and nothing else:
 *   persist       the fixed list UNIT and the files of calibration/online; never secnvm, certificates or data
 *   modem_X       (X: the slot in use) the fixed list, and the segments of the audio and video images
 *   bluetooth_X   the Bluetooth patch and settings, where there is such a partition
 *   super         its table, and in vendor_X the fixed list. Each block is checked against the partition's hash tree
 *   metadata      two names in ota: whether vendor_X still lies half in an update's snapshot; then it is left alone
 *   the disk      the partition table, for the slot in use, if the bootloader did not name it
 * The firmware that is flashed into a chip (the headset MCU's, the backlight MCU's) is in no list.
 *
 * Output, for `files`: `fw NAME SIZE WHERE`, `unit NAME SIZE`, `missing NAME WHY`, `fail PARTITION WHY` (none of its
 * files), `note TEXT`; last `OQVR_PARTS_END RC`. RC 1: a partition could not be read; what the others gave is in OUT.
 * No contents and no sums of calibration are printed.
 *
 * Test mode: with OQVR_TEST_ROOT (a directory with a file OQVR_TEST_ROOT) every path but OUT is under it and partitions
 * are plain files. Without it the program runs on this headset only.
 */
#define _GNU_SOURCE
#include "parts.h"
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/vfs.h>
#include <unistd.h>

#define TOTAL_MAX	(64u * MIB)	/* as for the app's archive */
#define UNIT_MAX	MIB		/* one calibration file */
#define ONLINE_MAX	32
#define SEGMENTS_MAX	100
#define UNIT_WAIT	30		/* tenths of a second for the second storage unit to appear */
#define TREE		"/sys/firmware/devicetree/base"

const char *root = "";
char err[ERR_MAX];

bool no(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(err, sizeof(err), fmt, ap);
	va_end(ap);
	return false;
}

void note(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	printf("note ");
	vprintf(fmt, ap);
	printf("\n");
	va_end(ap);
}

static void end(int rc) __attribute__((noreturn));
static void end(int rc)
{
	printf("OQVR_PARTS_END %d\n", rc);
	exit(fflush(stdout) ? 1 : rc);
}

void *xalloc(size_t n)
{
	void *p = calloc(1, n ? n : 1);

	if (!p) {
		printf("fail memory %zu bytes\n", n);
		end(1);
	}
	return p;
}

uint8_t *fs_file(struct fs *f, const char *path, size_t max, size_t *n)
{
	return f->fat ? fat_file(f, path, max, n) : ext4_file(f, path, max, n);
}

bool fs_names(struct fs *f, const char *path, name_fn fn, void *arg)
{
	return f->fat ? fat_names(f, path, fn, arg) : ext4_names(f, path, fn, arg);
}

/* ---- where files come from ---- */
struct place {
	struct dev dev;
	struct vol vol;
	struct fs fs;
	bool open;
	char name[37];
};
static struct place vendor, modem, bluetooth, persist;
static bool failed;

#define H "qcom/sm8250/oculus/hollywood/"
#define Q "ath11k/QCA6390/hw2.0/"
/* As in apk/collect.sh: the first place that has the file wins */
static const struct { const char *name; struct { struct place *in; const char *path; } from[2]; } FIRMWARE[] = {
	{"qcom/a650_sqe.fw", {{&vendor, "firmware/a650_sqe.fw"}}},
	{"qcom/a650_gmu.bin", {{&vendor, "firmware/a650_gmu.bin"}}},
	{H "a650_zap.mbn", {{&vendor, "firmware/a650_zap.elf"}}},
	{H "CM710X.bin", {{&vendor, "firmware/CM710X.bin"}}},
	{Q "amss.bin", {{&modem, "image/qca6390/amss20.bin"}}},
	{Q "m3.bin", {{&modem, "image/qca6390/m3.bin"}}},
	{Q "board.bin", {{&modem, "image/qca6390/bdwlan.elf"}, {&vendor, "etc/wifi/bdwlan.elf"}}},
	{H "venus.mdt", {{&modem, "image/venus.mdt"}}},
	{H "adsp.mdt", {{&modem, "image/adsp.mdt"}}},
};
static const struct { struct place *in; const char *dir; } BT[] = {
	{&bluetooth, "image"}, {&modem, "image"}, {&vendor, "bt_firmware/image"}, {&vendor, "firmware"},
};
static const char *const UNIT[] = {
	"wlan_mac.bin", "calibration/camera_calibration.json", "calibration/imu_calibration.json",
	"calibration/mag_calibration.json", "calibration/display/screen_offset.json",
	"calibration/display/uniformity.json", "calibration/audio/mic",
	"IPD_MIN", "IPD_MID", "IPD_MAX", "IPD_MIN_ADC", "IPD_MID_ADC", "IPD_MAX_ADC",
};

static void place_close(struct place *p)
{
	if (p->open)
		fs_close(&p->fs);
	vol_free(&p->vol);
	dev_close(&p->dev);
	p->open = false;
}

/* ---- what goes out ---- */
static int out = -1;
static size_t total;

static bool put(const char *name, const uint8_t *data, size_t n)
{
	char dir[256];
	int fd;
	bool ok = true;

	if (total + n > TOTAL_MAX)
		return no("over the limit for all files");
	for (const char *s = name; (s = strchr(s, '/')); s++) {
		snprintf(dir, sizeof(dir), "%.*s", (int)(s - name), name);
		if (mkdirat(out, dir, 0700) && errno != EEXIST)
			return no("no directory in RAM: %s", strerror(errno));
	}
	fd = openat(out, name, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
	if (fd < 0)
		return no("not written to RAM: %s", strerror(errno));
	for (size_t done = 0; done < n && ok; ) {
		ssize_t r = write(fd, data + done, n - done);

		ok = r > 0 || no("not written to RAM: %s", strerror(errno));
		done += ok ? (size_t)r : 0;
	}
	if (close(fd) && ok)
		ok = no("not written to RAM: %s", strerror(errno));
	if (ok)
		total += n;
	else
		unlinkat(out, name, 0);
	return ok;
}

static bool copy(struct place *from, const char *path, const char *top, const char *name, size_t max)
{
	char to[256];
	size_t n = 0;
	uint8_t *data;
	bool ok;

	if (!from->open)
		return no("%s was not read", from->name);
	if (!(data = fs_file(&from->fs, path, max, &n)))
		return false;
	snprintf(to, sizeof(to), "%s/%s", top, name);
	ok = put(to, data, n);
	free(data);
	if (ok && *top == 'f')
		printf("fw %s %zu %s:%s\n", name, n, from->name, path);
	else if (ok)
		printf("unit %s %zu\n", name, n);
	return ok;
}

static void copy_firmware(const char *name, struct place *from, const char *path)
{
	if (!copy(from, path, "firmware", name, TOTAL_MAX))
		printf("missing %s %s\n", name, err);
}

/* ---- names found in directories ---- */
struct found {
	char name[SEGMENTS_MAX][64];
	int n;
	bool (*fits)(const char *);
	bool more;
};

static void keep(const char *name, void *arg)
{
	struct found *f = arg;
	int at;

	if (strlen(name) >= sizeof(f->name[0]) || !f->fits(name))
		return;
	if (f->n == SEGMENTS_MAX) {
		f->more = true;
		return;
	}
	for (at = 0; at < f->n && strcmp(f->name[at], name) < 0; at++)
		;
	memmove(f->name[at + 1], f->name[at], (f->n++ - at) * sizeof(f->name[0]));
	strcpy(f->name[at], name);
}

static bool digit(char c) { return c >= '0' && c <= '9'; }
static bool hex(char c) { return digit(c) || (c >= 'a' && c <= 'f'); }
static bool segment(const char *n)
{
	size_t k = !strncmp(n, "venus.b", 7) ? 7 : !strncmp(n, "adsp.b", 6) ? 6 : 0;

	return k && digit(n[k]) && digit(n[k + 1]) && !n[k + 2];
}
static bool bt_patch(const char *n) { return !strncmp(n, "htbtfw", 6) && hex(n[6]) && hex(n[7]) && !strcmp(n + 8, ".tlv"); }
static bool bt_settings(const char *n) { return !strncmp(n, "htnv", 4) && hex(n[4]) && hex(n[5]) && !strcmp(n + 6, ".bin"); }
static bool plain(const char *n)
{
	return *n && strcmp(n, ".") && strcmp(n, "..") &&
	       strspn(n, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789._-") == strlen(n);
}

static void firmware(void)
{
	static struct found f;
	char name[128], path[128];

	for (size_t i = 0; i < sizeof(FIRMWARE) / sizeof(*FIRMWARE); i++) {
		const char *n = FIRMWARE[i].name;
		bool ok = copy(FIRMWARE[i].from[0].in, FIRMWARE[i].from[0].path, "firmware", n, TOTAL_MAX);

		if (!ok && FIRMWARE[i].from[1].in)
			ok = copy(FIRMWARE[i].from[1].in, FIRMWARE[i].from[1].path, "firmware", n, TOTAL_MAX);
		if (!ok)
			printf("missing %s %s\n", n, err);
	}
	f = (struct found){ .fits = segment };
	if (modem.open && !fs_names(&modem.fs, "image", keep, &f))
		printf("missing segments %s\n", err);
	for (int i = 0; i < f.n; i++) {
		snprintf(name, sizeof(name), H "%s", f.name[i]);
		snprintf(path, sizeof(path), "image/%s", f.name[i]);
		copy_firmware(name, &modem, path);
	}
	for (int kind = 0; kind < 2; kind++) {
		char seen[SEGMENTS_MAX][64];
		int n_seen = 0;

		for (size_t d = 0; d < sizeof(BT) / sizeof(*BT); d++) {
			f = (struct found){ .fits = kind ? bt_settings : bt_patch };
			if (!BT[d].in->open || !fs_names(&BT[d].in->fs, BT[d].dir, keep, &f))
				continue;
			for (int i = 0; i < f.n; i++) {
				bool had = n_seen == SEGMENTS_MAX;

				for (int k = 0; k < n_seen && !had; k++)
					had = !strcmp(seen[k], f.name[i]);
				if (had)
					continue;
				strcpy(seen[n_seen++], f.name[i]);
				snprintf(name, sizeof(name), "qca/%s", f.name[i]);
				snprintf(path, sizeof(path), "%s/%s", BT[d].dir, f.name[i]);
				copy_firmware(name, BT[d].in, path);
			}
		}
		if (!n_seen)
			printf("missing qca/%s not there\n", kind ? "htnv??.bin" : "htbtfw??.tlv");
	}
}

static void calibration(void)
{
	static struct found f;
	char path[128];

	for (size_t i = 0; i < sizeof(UNIT) / sizeof(*UNIT); i++)
		if (!copy(&persist, UNIT[i], "persist", UNIT[i], UNIT_MAX))
			printf("missing %s %s\n", UNIT[i], err);
	f = (struct found){ .fits = plain };
	if (!persist.open || !fs_names(&persist.fs, "calibration/online", keep, &f))
		return;		/* there is none until Android has made one */
	for (int i = 0; i < f.n && i < ONLINE_MAX; i++) {
		snprintf(path, sizeof(path), "calibration/online/%s", f.name[i]);
		if (!copy(&persist, path, "persist", path, UNIT_MAX))
			printf("missing %s %s\n", path, err);
	}
	if (f.more || f.n > ONLINE_MAX)
		note("more than %d online calibrations: the others are left out", ONLINE_MAX);
}

/* ---- the partitions ---- */
static void lost(struct place *p)
{
	printf("fail %s %s\n", p->name, err);
	failed = true;
	place_close(p);
}

static void plain_open(struct place *p, const char *name, const char *slot, bool fat)
{
	snprintf(p->name, sizeof(p->name), "%s%s", name, slot);
	if (!dev_open(&p->dev, p->name)) {
		lost(p);
		return;
	}
	vol_plain(&p->vol, &p->dev);
	p->open = fat ? fat_open(&p->fs, &p->vol) : ext4_open(&p->fs, &p->vol);
	if (!p->open)
		lost(p);
}

struct look { const char *name; bool hit; };
static void look_for(const char *name, void *arg)
{
	struct look *l = arg;

	l->hit |= !strcmp(name, l->name);
}

/*
 * After an update Android may run for a while from snapshots: what super holds of a partition is then the old version or
 * a mixture. Android's own signs of it, which it removes when the update is merged.
 */
static bool unfinished(const char *part)
{
	struct place m = { .dev.fd = -1, .name = "metadata" };
	struct look boot = { .name = "snapshot-boot" }, snap = { .name = part };

	if (dev_open(&m.dev, m.name)) {
		vol_plain(&m.vol, &m.dev);
		m.open = ext4_open(&m.fs, &m.vol);
	}
	if (!m.open)
		note("not known whether an update is unfinished: %s", err);
	else if (fs_names(&m.fs, "ota", look_for, &boot) && boot.hit)
		fs_names(&m.fs, "ota/snapshots", look_for, &snap);
	place_close(&m);
	return snap.hit;
}

static void vendor_open(const char *slot)
{
	struct place *p = &vendor;
	bool tree = false;

	snprintf(p->name, sizeof(p->name), "vendor%s", slot);
	if (!dev_open(&p->dev, "super") || !vol_logical(&p->vol, &p->dev, p->name, slot[1] - 'a') ||
	    !vol_tree(&p->vol, &tree)) {
		lost(p);
		return;
	}
	if (unfinished(p->name)) {
		no("a Quest OS update is not finished; start Quest OS once and leave it on for a while");
		lost(p);
		return;
	}
	if (!tree)
		note("%s has no hash tree of its own: read unchecked", p->name);
	p->open = ext4_open(&p->fs, &p->vol);
	if (!p->open)
		lost(p);
}

/* The modem partition is on another storage unit, which the kernel may still be looking at */
static void unit_wait(const char *slot)
{
	char prop[512], name[16];
	struct dev d;

	snprintf(prop, sizeof(prop), "%s" TREE "/soc@0/ufshc@1d84000/oculus,second-read-only-unit", root);
	snprintf(name, sizeof(name), "modem%s", slot);
	if (access(prop, F_OK))
		return;
	for (int i = 0; i < UNIT_WAIT; i++) {
		if (dev_open(&d, name)) {
			dev_close(&d);
			return;
		}
		usleep(100000);
	}
}

static int files(const char *dir)
{
	struct statfs s;
	struct dev d;
	char slot[3], name[16];

	out = open(dir, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
	/* tmpfs, or the initramfs's own ramfs */
	if (out < 0 || fstatfs(out, &s) || (!*root && s.f_type != 0x01021994 && s.f_type != (__typeof__(s.f_type))0x858458f6)) {
		printf("fail %s it is no directory in RAM\n", dir);
		return 1;
	}
	persist.dev.fd = vendor.dev.fd = modem.dev.fd = bluetooth.dev.fd = -1;
	plain_open(&persist, "persist", "", false);
	if (slot_find(slot)) {
		unit_wait(slot);
		vendor_open(slot);
		plain_open(&modem, "modem", slot, true);
		/* Not every version has this one; the same files may be in the modem's */
		snprintf(name, sizeof(name), "bluetooth%s", slot);
		if (dev_open(&d, name)) {
			dev_close(&d);
			plain_open(&bluetooth, "bluetooth", slot, true);
		}
	} else {
		printf("fail slot %s\n", err);
		failed = true;
		strcpy(vendor.name, "vendor");
		strcpy(modem.name, "modem");
	}
	firmware();
	calibration();
	place_close(&vendor);
	place_close(&modem);
	place_close(&bluetooth);
	place_close(&persist);
	return failed;
}

static bool right_headset(void)
{
	char b[256];
	int fd = open(TREE "/compatible", O_RDONLY | O_CLOEXEC);
	ssize_t n = fd < 0 ? -1 : read(fd, b, sizeof(b));

	if (fd >= 0)
		close(fd);
	return n > 0 && memmem(b, n, "oculus,hollywood", sizeof("oculus,hollywood"));
}

int main(int argc, char **argv)
{
	const char *t = getenv("OQVR_TEST_ROOT");
	char mark[512];
	int rc;

	umask(077);
	if (argc != 3 || (strcmp(argv[1], "files") && strcmp(argv[1], "system"))) {
		fprintf(stderr, "usage: oqvr-parts files OUT | system PARTITION\n");
		return 2;
	}
	if (t && *t) {
		snprintf(mark, sizeof(mark), "%s/OQVR_TEST_ROOT", t);
		if (*t != '/' || !t[1] || access(mark, F_OK)) {
			fprintf(stderr, "oqvr-parts: OQVR_TEST_ROOT has no marker file\n");
			return 2;
		}
		root = t;
	} else if (!right_headset()) {
		fprintf(stderr, "oqvr-parts: this is not the headset it is for\n");
		return 2;
	}
	if (!strcmp(argv[1], "files")) {
		rc = files(argv[2]);
	} else if ((rc = !system_show(argv[2]))) {
		printf("fail %s %s\n", argv[2], err);
	}
	end(rc);
}
