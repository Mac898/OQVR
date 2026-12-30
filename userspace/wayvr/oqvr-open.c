// SPDX-License-Identifier: GPL-3.0-or-later
// oqvr-open NAME: ask for the installed program NAME from inside WayVR's sandbox, where nothing can start one itself.
//
// Sends the name to oqvr-launch.socket and prints its answer (`ok TEXT` or `err TEXT`). A refusal, and that the program
// runs already, is also shown in WayVR as a notice under the program's name in the list, over WayVR's own notice port on
// the sandbox's loopback. Exit: 0 started or running already, 1 refused,
// 64 usage.
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

#define SOCK "/run/oqvr-launch/sock"
#define LIST "/run/oqvr-programs/share/applications/%s.desktop"
#define NOTICE_PORT 42069
#define WAIT_SECS 45
#define NAME_MAX_LEN 64

static void ask(const char *name, char *got, size_t size)
{
	struct sockaddr_un a = { .sun_family = AF_UNIX, .sun_path = SOCK };
	struct timeval tv = { .tv_sec = WAIT_SECS };
	char line[NAME_MAX_LEN + 2];
	size_t n = 0;
	ssize_t r;
	int len = snprintf(line, sizeof(line), "%s\n", name);
	int s = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);

	if (s < 0 || setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)) ||
	    connect(s, (struct sockaddr *)&a, sizeof(a)) || write(s, line, len) != len) {
		snprintf(got, size, "err the program launcher cannot be reached (%s)", strerror(errno));
	} else {
		while (n < size - 1 && (r = read(s, got + n, size - 1 - n)) > 0)
			n += r;
		got[n] = 0;
		got[strcspn(got, "\n")] = 0;
		if (!got[0])
			snprintf(got, size, "err no answer");
	}
	if (s >= 0)
		close(s);
}

// Printable ASCII only, without what JSON would need escaped.
static void plain(char *s)
{
	for (; *s; s++)
		if (*s < ' ' || *s > '~' || *s == '"' || *s == '\\')
			*s = ' ';
}

// What the list calls the program NAME, else NAME.
static void listed_name(const char *name, char *out, size_t size)
{
	char p[sizeof(LIST) + NAME_MAX_LEN], l[256];
	FILE *f;

	snprintf(out, size, "%s", name);
	snprintf(p, sizeof(p), LIST, name);
	f = fopen(p, "re");
	while (f && fgets(l, sizeof(l), f))
		if (!strncmp(l, "Name=", 5) && l[5] > ' ') {
			l[strcspn(l, "\n")] = 0;
			snprintf(out, size, "%.*s", (int)size - 1, l + 5);
			break;
		}
	if (f)
		fclose(f);
}

static void notice(const char *title, const char *why)
{
	struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(NOTICE_PORT),
				 .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
	char msg[768];
	int len = snprintf(msg, sizeof(msg),
			   "{\"messageType\":1,\"title\":\"%s\",\"content\":\"%s\",\"timeout\":6.0}", title, why);
	int s = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);

	if (s < 0)
		return;
	if (sendto(s, msg, len, 0, (struct sockaddr *)&a, sizeof(a)) < 0)
		perror("oqvr-open: notice");
	close(s);
}

int main(int argc, char **argv)
{
	char got[400], name[NAME_MAX_LEN + 1], title[NAME_MAX_LEN + 20];

	if (argc != 2 || strlen(argv[1]) > NAME_MAX_LEN || strchr(argv[1], '\n')) {
		fprintf(stderr, "usage: oqvr-open NAME\n");
		return 64;
	}
	signal(SIGPIPE, SIG_IGN);
	ask(argv[1], got, sizeof(got));
	listed_name(argv[1], name, sizeof(name));
	plain(name);
	plain(got);
	printf("oqvr-open: %s: %s\n", name, got);
	if (!strncmp(got, "ok", 2)) {
		if (strstr(got, " runs already"))
			notice(name, "It runs already.");
		return 0;
	}
	snprintf(title, sizeof(title), "%s did not start", name);
	notice(title, strncmp(got, "err ", 4) ? got : got + 4);
	return 1;
}
