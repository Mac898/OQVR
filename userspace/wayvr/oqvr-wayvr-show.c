// SPDX-License-Identifier: GPL-3.0-or-later
// oqvr-wayvr-show: open WayVR on its list of programs (the system menu's Programs, oqvr-wayvr-show.service).
//
// Sends WayVR fixed messages over its command socket, an abstract one in WayVR's own network namespace, which the
// unit joins: the dashboard goes to its programs tab, and is shown. Then a question whose answer says that WayVR has read
// them. Each packet is a length (32 bits, big-endian) and that much JSON. Exit: 0 done, 1 not (the reason is printed).
#include <arpa/inet.h>
#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

#define SOCK "/tmp/wayvr_ipc.sock"
#define WAIT_SECS 5
#define PACKET_MAX (128 * 1024)

static const char *const messages[] = {
	"{\"Handshake\":{\"protocol_version\":6,\"magic\":\"wayvr_ipc\",\"client_name\":\"oqvr-wayvr-show\"}}",
	"{\"WlxPanelModify\":{\"overlay\":\"Dashboard\",\"element\":\"apps\",\"command\":{\"SetText\":\"\"}}}",
	"{\"WlxOverlaySetVisible\":[\"Dashboard\",true]}",
	"{\"WlxOverlayList\":[1,{\"visible\":true,\"hidden\":false}]}",
};

static int all(int s, char *p, size_t n)
{
	while (n) {
		ssize_t r = read(s, p, n);

		if (r <= 0)
			return -1;
		p += r;
		n -= r;
	}
	return 0;
}

int main(void)
{
	static char got[PACKET_MAX + 1];
	struct sockaddr_un a = { .sun_family = AF_UNIX };
	struct timeval tv = { .tv_sec = WAIT_SECS };
	int s = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	uint32_t n;

	// abstract: the name after a zero byte
	memcpy(a.sun_path + 1, SOCK, sizeof(SOCK) - 1);
	if (s < 0 || setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)) ||
	    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv)) ||
	    connect(s, (struct sockaddr *)&a, offsetof(struct sockaddr_un, sun_path) + sizeof(SOCK))) {
		printf("oqvr-wayvr-show: WayVR cannot be reached: %s\n", strerror(errno));
		return 1;
	}
	for (size_t i = 0; i < sizeof(messages) / sizeof(messages[0]); i++) {
		size_t len = strlen(messages[i]);

		n = htonl(len);
		if (send(s, &n, 4, MSG_NOSIGNAL) != 4 || send(s, messages[i], len, MSG_NOSIGNAL) != (ssize_t)len) {
			printf("oqvr-wayvr-show: WayVR took no message: %s\n", strerror(errno));
			return 1;
		}
	}
	for (;;) {
		errno = 0;
		if (all(s, (char *)&n, 4) || ntohl(n) > PACKET_MAX || all(s, got, ntohl(n))) {
			printf("oqvr-wayvr-show: no answer from WayVR (%s)\n", errno ? strerror(errno) : "closed");
			return 1;
		}
		got[ntohl(n)] = 0;
		if (strstr(got, "WlxOverlayListResponse"))
			break;
		if (strstr(got, "\"Disconnect\"")) {
			printf("oqvr-wayvr-show: WayVR refused: %.200s\n", got);
			return 1;
		}
	}
	printf("oqvr-wayvr-show: WayVR opens its programs\n");
	return 0;
}
