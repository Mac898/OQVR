// SPDX-License-Identifier: GPL-3.0-or-later
// Android or Linux at power-on: the command and argument fields of the bootloader's message, at the start of `misc`.
//
//   bytes 0 to 31     the command. "boot-recovery": the bootloader takes `recovery`, where the starter is, at every start.
//                     It never clears it
//   bytes 64 to 831   the arguments. "--oqvr-starts=N" makes the request ours; N counts starts that have not come up
//
// Linux as the choice is that request, Android is an empty command. Nothing else in `misc` is changed, and a request
// of Android's own (a factory reset, a rescue) is never written over. The first 4096 bytes go out in one write, the
// size of the storage's block, so a power cut leaves the old or the new field, not a mix.
//
// Only a file can be written so far: a block device is refused.
#include "starter.h"
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define BLOCK 4096
#define COMMAND_LEN 32
#define ARGS_AT 64
#define ARGS_LEN 768
#define OURS "recovery\n--oqvr-starts="

static const char *parse(const uint8_t *b, struct choice *c)
{
	const char *a = (const char *)b + ARGS_AT;
	size_t k = strlen(OURS);

	memset(c, 0, sizeof *c);
	if (!b[0] || b[0] == 0xff) {            // 0xff: erased, which the bootloader takes as empty too
		// no command, but arguments of Android's: the bootloader menu's factory reset, which starts recovery once
		if (strncmp(a, "recovery\n--", 11) || !strncmp(a, OURS, k))
			return NULL;
	}
	c->kind = REQ_OTHER;
	for (int i = 0; i < 32 && b[0] != 0xff && b[i]; i++)
		c->command[i] = b[i] >= ' ' && b[i] < 127 ? b[i] : '?';
	for (int i = 0; i < 160 && a[i]; i++)
		c->args[i] = a[i] >= ' ' && a[i] < 127 ? a[i] : ' ';
	if (strcmp(c->command, "boot-recovery") || strncmp(a, OURS, k))
		return NULL;
	c->kind = REQ_OURS;
	// a count that cannot be read counts as too many: the way out is Android
	c->starts = a[k] >= '0' && a[k] <= '9' && a[k + 1] == '\n' && !a[k + 2] ? a[k] - '0' : 9;
	return NULL;
}

const char *choice_read(int fd, struct choice *c)
{
	uint8_t b[BLOCK];

	memset(c, 0, sizeof *c);
	if (fd < 0 || pread(fd, b, BLOCK, 0) != BLOCK)
		return "misc cannot be read";
	return parse(b, c);
}

const char *choice_write(const char *path, enum req want, int starts)
{
	uint8_t b[BLOCK] __attribute__((aligned(BLOCK))), back[BLOCK] __attribute__((aligned(BLOCK)));
	const char *why = NULL;
	struct choice c;
	struct stat st;
	int fd = open(path, O_RDWR | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);

	if (fd < 0)
		return "misc cannot be opened for writing";
	if (fstat(fd, &st) || !S_ISREG(st.st_mode))
		why = "writing to a block device is not enabled in this build";
	else if (pread(fd, b, BLOCK, 0) != BLOCK)
		why = "misc cannot be read";
	else if (parse(b, &c), c.kind == REQ_OTHER)
		why = "misc holds a request of Android's";
	if (!why) {
		memset(b, 0, COMMAND_LEN);
		memset(b + ARGS_AT, 0, ARGS_LEN);
		if (want == REQ_OURS) {
			memcpy(b, "boot-recovery", 13);
			snprintf((char *)b + ARGS_AT, ARGS_LEN, OURS "%d\n", starts < 0 ? 0 : starts > 9 ? 9 : starts);
		}
		// writes: the two fields of misc, inside its first block
		if (pwrite(fd, b, BLOCK, 0) != BLOCK || fsync(fd))
			why = "writing misc failed";
		else if (posix_fadvise(fd, 0, BLOCK, POSIX_FADV_DONTNEED), pread(fd, back, BLOCK, 0) != BLOCK ||
			 memcmp(b, back, BLOCK))
			why = "misc reads back different";
	}
	close(fd);
	return why;
}

int choice_main(int argc, char **argv)
{
	const char *why = NULL, *path = argc > 1 ? argv[1] : "", *verb = argc > 2 ? argv[2] : "show";
	struct choice c;
	int fd;

	if (argc < 2) {
		fprintf(stderr, "usage: choice MISC [show | linux | android | came-up]\n"
			"  linux    Linux at power-on\n  android  Android at power-on\n"
			"  came-up  Linux has shown its first picture: the failed starts are forgotten\n");
		return 2;
	}
	fd = open(path, O_RDONLY | O_CLOEXEC);
	why = choice_read(fd, &c);
	if (fd >= 0)
		close(fd);
	if (!why && !strcmp(verb, "linux"))
		why = c.kind == REQ_OURS ? NULL : choice_write(path, REQ_OURS, 0);
	else if (!why && !strcmp(verb, "android"))
		why = c.kind == REQ_NONE ? NULL : choice_write(path, REQ_NONE, 0);
	else if (!why && !strcmp(verb, "came-up"))
		why = c.kind != REQ_OURS || !c.starts ? NULL : choice_write(path, REQ_OURS, 0);
	else if (!why && strcmp(verb, "show"))
		why = "unknown word";
	if (why) {
		fprintf(stderr, "choice: %s\n", why);
		return 1;
	}
	fd = open(path, O_RDONLY | O_CLOEXEC);
	choice_read(fd, &c);
	close(fd);
	if (c.kind == REQ_OTHER)
		printf("other %s %s\n", c.command, c.args);
	else
		printf(c.kind == REQ_OURS ? "linux %d\n" : "android\n", c.starts);
	return 0;
}

#ifdef CHOICE_MAIN
int main(int argc, char **argv) { return choice_main(argc, argv); }
#endif
