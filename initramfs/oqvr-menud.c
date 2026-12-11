// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * oqvr-menud: the in-headset menus' backend. One root process; the menus (the client's GUI, later a runtime
 * overlay) ask it for status and actions over a Unix stream socket, one verb per line. It never takes a path or a
 * command from a client: every verb maps to one fixed action below, every argument is checked against a fixed
 * shape, and programs run with a fixed argv (no shell) and a fixed environment.
 *
 *   oqvr-menud [--socket PATH] [--log PATH] [--wifi] [--bt] [--seconds N]
 *   oqvr-menud --selftest
 *
 * Protocol: a request is one line of printable ASCII words separated by single spaces (at most 1023 bytes). The
 * answer is zero or more data lines, then one line "ok [TEXT]" or "err TEXT". Only clients of this program's own
 * user (root on the headset) are served (SO_PEERCRED).
 *
 *   ping                          ok oqvr-menud 1
 *   help                          the verb list
 *   status                        monitor STATE-LINE | client LINE | vol LINE | volume LINE | bt mode MODE |
 *                                 wifi KEY=VALUE..., then ok. volume: the read-write volume as the kernel's userdata
 *                                 handoff reports it and whether it is mounted, or "none (...)"; bt mode: off,
 *                                 query-only (hci_uart's query_only: the chip's version read, then powered off) or
 *                                 full (hci0 there without it); reads only
 *   warn                          the monitor's state line (/tmp/oqvr/monitor/state), or "monitor none"
 *   watch                         ok, then "state LINE" whenever the monitor's state line changes (checked each
 *                                 second) and "menu open|closed" whenever the system menu opens or closes; the
 *                                 current ones at once
 *   menu                          menu open|closed: the system menu's state as last set here
 *   menu open|close|toggle        set it; a change goes to every watcher. The runtime (the Meta button) and the
 *                                 menu itself (its own close) set it; the runtime watches, so an application loses
 *                                 its focus while the menu is open and gets it back when the menu closes
 *   vol get|up|down [OUT]         oqvr-vol of the client bundle, as is (its ceilings and floor are the only ones)
 *   vol set DB [OUT]              DB 0 or a negative whole number, OUT headphone|speaker
 *   app list                      the fixed app table: lobby
 *   app launch NAME               oqvr-client start with NAME's fixed command
 *   app stop                      oqvr-client stop menu
 *   app status                    oqvr-client status
 *   sleep                         a sleep request to the power key's sleep daemon (its state dir: request), only
 *                                 while it runs and reports awake; the daemon runs its own sleep hook
 *   return                        the init's return request (/tmp/oqvr/boot-return), as the power key's 3-6 s hold
 *   wifi status                   wpa_supplicant's STATUS (a few keys); reads only
 *   wifi list                     its last SCAN_RESULTS: "net BSSID FREQ SIGNAL FLAGS SSIDHEX"; reads only
 *   wifi saved                    its networks (LIST_NETWORKS): "saved ID SSIDHEX FLAGS" (FLAGS "-" if none, else
 *                                 e.g. [CURRENT]); reads only
 *   wifi forget ID                REMOVE_NETWORK of one of those networks (the saved one too): see below
 *   wifi scan                     SCAN                                                       (--wifi only)
 *   wifi connect SSIDHEX [PSKHEX] a new network: SSID (1-32 bytes, hex), passphrase (8-63 printable characters,
 *                                 hex; none: an open network); selected, then the lease once associated
 *                                                                                            (--wifi only)
 *   bt list                       the devices bluetoothd knows (bluetoothctl devices, devices Paired, devices
 *                                 Connected): "dev ADDR connected|paired|seen NAME"; full mode only; reads only
 *   bt scan                       discovery for BT_SCAN_S seconds (bluetoothctl --timeout N scan on)   (--bt only)
 *   bt pair ADDR                  bluetoothctl --agent NoInputNoOutput pair ADDR, then trust ADDR      (--bt only)
 *   bt connect|disconnect ADDR    bluetoothctl connect|disconnect ADDR                                 (--bt only)
 *   bt forget ADDR                bluetoothctl remove ADDR                                             (--bt only)
 *
 * The Wi-Fi changes (scan, connect and the lease after them) are off unless --wifi is given. The lease is the
 * bring-up's own: udhcpc in the image's root with its wlan-lease script (which moves the SSH server's address and
 * the wlan0 filter's subnet with the lease).
 *
 * Forget removes one network block (its SSID, passphrase and settings) from the running wpa_supplicant's memory, in
 * the image's root in RAM; if it was the current network, wpa_supplicant disconnects from it. That is the only copy
 * on the Linux side: the bring-up deleted the credential file once wpa_supplicant had read it, and nothing here ever
 * asks wpa_supplicant to save its configuration. The app's copy on Android is untouched, so the network is back at
 * the next start. Without --wifi nothing follows (no other network is selected, no lease is taken: the wlan0
 * address, the SSH server and the filter stay as they are); with --wifi the other networks are enabled again and the
 * lease follows the next association, as after a connect.
 *
 * Bluetooth: the actions (scan, pair, connect, disconnect, forget) are off unless --bt is given, and need full mode.
 * They run the image's bluetoothctl (BlueZ's command line client of bluetoothd) in the image's root with a fixed
 * argv; the address is checked as AA:BB:CC:DD:EE:FF first. Forget removes the device and its keys from bluetoothd,
 * which keeps them in its state directory in the image's root, in RAM: gone at the return to Android anyway.
 * Pairing has no passkey entry here: only devices that pair without one (most headphones) can pair.
 *
 * The passphrase: it is only ever in the request line and in the one command to wpa_supplicant's control socket;
 * both buffers are wiped right after use. It is never logged (a connect is logged as its SSID only), never echoed,
 * never written to a file. Networks added here live in wpa_supplicant's memory until the return to Android.
 *
 * Files (under OQVR_TEST_ROOT in test mode: a directory holding the file OQVR_TEST_ROOT):
 *   /tmp/oqvr/menu/sock                 the socket (directory 0700, socket 0600)
 *   /tmp/oqvr/monitor/state             read: the init's monitor's state line
 *   /tmp/oqvr/sleep/state, request      read: the sleep daemon's state; written: the sleep request
 *   /tmp/oqvr/boot-return               written: the return request
 *   /sys/kernel/quest2_handoff/status   read: its volume line
 *   /proc/self/mounts                   read: where the volume's device is mounted
 *   /bin/oqvr-client, /bin/chroot       run
 *   /stage2/opt/oqvr/wv/bin/oqvr-vol    run
 *   /stage2/opt/oqvr/lobby              the lobby's start command (given to oqvr-client)
 *   /sys/module/hci_uart/parameters/query_only, /sys/class/bluetooth/hci0   read: the Bluetooth mode
 *   /stage2/run/wpa_supplicant/wlan0    wpa_supplicant's control socket
 *   bluetoothctl in /stage2             run through /bin/chroot
 * Programs run with PATH=/usr/sbin:/usr/bin:/sbin:/bin, at most RUN_MAX_S seconds (the lease LEASE_MAX_S, the
 * Bluetooth actions BT_MAX_S), then SIGTERM to their process group and SIGKILL 2 s later; at most OUT_MAX bytes of
 * their output are kept. Requests are answered one at a time: a Bluetooth action holds the others up while it runs.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define SOCK_PATH "/tmp/oqvr/menu/sock"
#define STATE_FILE "/tmp/oqvr/monitor/state"
#define SLEEP_DIR "/tmp/oqvr/sleep"
#define RETURN_FILE "/tmp/oqvr/boot-return"
#define HANDOFF_STATUS "/sys/kernel/quest2_handoff/status"
#define MOUNTS "/proc/self/mounts"
#define VOL_DEV "/dev/mapper/qkx-vol"
#define CLIENT_BIN "/bin/oqvr-client"
#define CHROOT_BIN "/bin/chroot"
#define S2 "/stage2"
#define VOL_BIN S2 "/opt/oqvr/wv/bin/oqvr-vol"
#define LOBBY_CMD S2 "/opt/oqvr/lobby"
#define WPA_CTRL S2 "/run/wpa_supplicant/wlan0"
#define LEASE_SCRIPT "/usr/local/share/udhcpc/wlan-lease.script"
#define BT_QUERY_ONLY "/sys/module/hci_uart/parameters/query_only"
#define BT_HCI "/sys/class/bluetooth/hci0"

#define LINE_MAX_B 1024
#define CLIENTS_MAX 8
#define OUT_MAX 4096
#define RUN_MAX_S 10
#define LEASE_MAX_S 40
#define WPA_WAIT_MS 5000
#define ASSOC_WAIT_S 60
#define LOG_MAX 262144
#define ADDED_MAX 16
#define BT_MAX_S 30
#define BT_SCAN_S 8
#define BT_DEVS_MAX 16

static char *ENV[] = { "PATH=/usr/sbin:/usr/bin:/sbin:/bin", "HOME=/root", NULL, NULL };

struct client {
	int fd;
	int watch;
	size_t len;
	char buf[LINE_MAX_B];
};

static struct {
	char root[256];
	char sock[512];
	const char *log_path;
	int log_fd;
	int wifi;
	int bt;
	long seconds;
	struct client cl[CLIENTS_MAX];
	char state[512];         /* the last monitor state line sent to watchers */
	int menu_open;           /* the system menu's state (the menu verb) */
	int added[ADDED_MAX];    /* networks this program added */
	int n_added;
	time_t lease_until;      /* a lease is pending until associated, at most until then (0: none) */
	char test_env[300];
} g = { .log_fd = 2 };

static volatile sig_atomic_t g_stop;

static void on_signal(int sig) { (void)sig; g_stop = 1; }

static void wipe(void *p, size_t n) { explicit_bzero(p, n); }

static void say(const char *fmt, ...)
{
	char b[600];
	struct timespec ts;
	va_list ap;
	int n;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	n = snprintf(b, sizeof(b), "oqvr-menud: [%ld] ", (long)ts.tv_sec);
	va_start(ap, fmt);
	vsnprintf(b + n, sizeof(b) - (size_t)n - 1, fmt, ap);
	va_end(ap);
	n = (int)strlen(b);
	b[n++] = '\n';
	if (g.log_path) {
		struct stat st;
		if (fstat(g.log_fd, &st) == 0 && st.st_size > LOG_MAX) {
			char old[520];
			snprintf(old, sizeof(old), "%s.1", g.log_path);
			rename(g.log_path, old);
			int fd = open(g.log_path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
			if (fd >= 0) {
				close(g.log_fd);
				g.log_fd = fd;
			}
		}
	}
	if (write(g.log_fd, b, (size_t)n) < 0) {
		/* nothing to do: the log is best effort */
	}
}

static void path(char *out, size_t n, const char *p) { snprintf(out, n, "%s%s", g.root, p); }

/* --- argument shapes ------------------------------------------------------------------------------------ */

/* A dB level as oqvr-vol takes it: 0 or -1..-99 (oqvr-vol checks the 3 dB grid and clamps). */
static int is_db(const char *s)
{
	if (!strcmp(s, "0"))
		return 1;
	if (s[0] != '-' || s[1] < '1' || s[1] > '9')
		return 0;
	if (!s[2])
		return 1;
	return s[2] >= '0' && s[2] <= '9' && !s[3];
}

static int is_uint(const char *s, int max_digits)
{
	int i;
	for (i = 0; s[i]; i++)
		if (s[i] < '0' || s[i] > '9' || i >= max_digits)
			return 0;
	return i > 0;
}

static int hexval(char c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	if (c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	if (c >= 'A' && c <= 'F')
		return c - 'A' + 10;
	return -1;
}

/* Decode hex s into out (at most max bytes); the byte count, or -1 for a bad shape. */
static int unhex(const char *s, unsigned char *out, int max)
{
	int n = 0;
	size_t l = strlen(s);
	if (l == 0 || l % 2 || (int)(l / 2) > max)
		return -1;
	for (; *s; s += 2) {
		int a = hexval(s[0]), b = hexval(s[1]);
		if (a < 0 || b < 0)
			return -1;
		out[n++] = (unsigned char)(a * 16 + b);
	}
	return n;
}

/* SSID hex: 1-32 bytes, lower-cased into out (for wpa_supplicant's unquoted hex form). */
static int ssid_hex(const char *s, char *out, size_t n)
{
	unsigned char b[32];
	int k = unhex(s, b, 32), i;
	if (k < 1 || (size_t)(2 * k + 1) > n)
		return -1;
	for (i = 0; i < k; i++)
		snprintf(out + 2 * i, 3, "%02x", b[i]);
	wipe(b, sizeof(b));
	return k;
}

/* Passphrase hex: 8-63 bytes, each printable ASCII (WPA's passphrase rule); decoded into out. */
static int psk_from_hex(const char *s, char *out)
{
	unsigned char b[63];
	int k = unhex(s, b, 63), i, ok = k >= 8;
	for (i = 0; ok && i < k; i++)
		if (b[i] < 0x20 || b[i] > 0x7e)
			ok = 0;
	if (ok) {
		memcpy(out, b, (size_t)k);
		out[k] = 0;
	}
	wipe(b, sizeof(b));
	return ok ? k : -1;
}

/* --- output to a client ------------------------------------------------------------------------------------- */

static void send_raw(struct client *c, const char *s, size_t n)
{
	while (n && c->fd >= 0) {
		ssize_t w = send(c->fd, s, n, MSG_NOSIGNAL);
		if (w < 0 && errno == EINTR)
			continue;
		if (w <= 0) {
			close(c->fd);
			c->fd = -1;
			return;
		}
		s += w;
		n -= (size_t)w;
	}
}

/* One line; control characters become '?'. */
static int reply(struct client *c, const char *fmt, ...)
{
	char b[1200];
	va_list ap;
	size_t i, n;

	va_start(ap, fmt);
	vsnprintf(b, sizeof(b) - 1, fmt, ap);
	va_end(ap);
	n = strlen(b);
	for (i = 0; i < n; i++)
		if ((unsigned char)b[i] < 0x20 || b[i] == 0x7f)
			b[i] = '?';
	b[n++] = '\n';
	send_raw(c, b, n);
	return 0;
}

/* Each line of text as "PREFIX line". */
static void reply_lines(struct client *c, const char *prefix, char *text)
{
	char *save = NULL, *l;
	for (l = strtok_r(text, "\n", &save); l; l = strtok_r(NULL, "\n", &save))
		reply(c, "%s %s", prefix, l);
}

/* --- programs ---------------------------------------------------------------------------------------------- */

/* Run argv[0] (a path under the root) with argv, a fixed environment and no stdin; its output (stdout and
 * stderr, at most OUT_MAX - 1 bytes) in out. The exit status, or -1 if it did not run or ran too long. */
static int run(char *const argv[], char *out, size_t outsz, int max_s)
{
	int p[2];
	pid_t pid;
	size_t got = 0;
	struct timespec t0, now;
	int status = 0, termed = 0;

	out[0] = 0;
	if (pipe2(p, O_CLOEXEC) < 0)
		return -1;
	pid = fork();
	if (pid < 0) {
		close(p[0]);
		close(p[1]);
		return -1;
	}
	if (pid == 0) {
		int nul = open("/dev/null", O_RDONLY);
		setsid();
		signal(SIGPIPE, SIG_DFL);
		if (nul >= 0)
			dup2(nul, 0);
		dup2(p[1], 1);
		dup2(p[1], 2);
		execve(argv[0], argv, ENV);
		_exit(127);
	}
	close(p[1]);
	clock_gettime(CLOCK_MONOTONIC, &t0);
	for (;;) {
		struct pollfd pf = { .fd = p[0], .events = POLLIN };
		clock_gettime(CLOCK_MONOTONIC, &now);
		long el = (now.tv_sec - t0.tv_sec) * 1000 + (now.tv_nsec - t0.tv_nsec) / 1000000;
		if (el >= max_s * 1000L) {
			if (termed == 0) {
				kill(-pid, SIGTERM);
				termed = 1;
				max_s += 2;
				continue;
			}
			kill(-pid, SIGKILL);
			termed = 2;
			break;
		}
		int r = poll(&pf, 1, 200);
		if (r < 0 && errno == EINTR)
			continue;
		if (r <= 0)
			continue;
		char b[512];
		ssize_t n = read(p[0], b, sizeof(b));
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			break;
		if (got < outsz - 1) {
			size_t k = (size_t)n < outsz - 1 - got ? (size_t)n : outsz - 1 - got;
			memcpy(out + got, b, k);
			got += k;
		}
	}
	close(p[0]);
	out[got] = 0;
	while (waitpid(pid, &status, 0) < 0 && errno == EINTR)
		;
	if (termed) {
		say("%s ran over %d s: stopped", argv[0], max_s);
		return -1;
	}
	return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

/* --- wpa_supplicant's control socket ------------------------------------------------------------------------- */

/* Send cmd, the answer (at most n - 1 bytes) in ans. 0 done, -1 not reachable or no answer in WPA_WAIT_MS. */
static int wpa(const char *cmd, char *ans, size_t n)
{
	struct sockaddr_un a = { .sun_family = AF_UNIX };
	sa_family_t af = AF_UNIX;
	char p[512];
	int fd, rc = -1;

	ans[0] = 0;
	path(p, sizeof(p), WPA_CTRL);
	if (strlen(p) >= sizeof(a.sun_path))
		return -1;
	strcpy(a.sun_path, p);
	fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
	if (fd < 0)
		return -1;
	/* autobind: an abstract address of our own, where the answer comes back */
	if (bind(fd, (struct sockaddr *)&af, sizeof(af)) < 0 || connect(fd, (struct sockaddr *)&a, sizeof(a)) < 0 ||
	    send(fd, cmd, strlen(cmd), 0) < 0)
		goto out;
	for (;;) {
		struct pollfd pf = { .fd = fd, .events = POLLIN };
		int r = poll(&pf, 1, WPA_WAIT_MS);
		if (r < 0 && errno == EINTR)
			continue;
		if (r <= 0)
			goto out;
		ssize_t k = recv(fd, ans, n - 1, 0);
		if (k < 0)
			goto out;
		ans[k] = 0;
		if (ans[0] == '<')          /* an event (we never attach; skipped anyway) */
			continue;
		rc = 0;
		break;
	}
out:
	close(fd);
	return rc;
}

static int wpa_ok(const char *cmd)
{
	char a[64];
	return wpa(cmd, a, sizeof(a)) == 0 && !strncmp(a, "OK", 2) ? 0 : -1;
}

/* wpa_supplicant's escaped SSID text (printf_encode) back to bytes, as hex in out. */
static void ssid_text_to_hex(const char *s, char *out, size_t n)
{
	size_t o = 0;
	while (*s && o + 3 <= n) {
		unsigned char c = (unsigned char)*s++;
		if (c == '\\' && *s) {
			char e = *s++;
			switch (e) {
			case 'n': c = '\n'; break;
			case 'r': c = '\r'; break;
			case 't': c = '\t'; break;
			case 'e': c = 27; break;
			case 'x':
				if (hexval(s[0]) >= 0 && hexval(s[1]) >= 0) {
					c = (unsigned char)(hexval(s[0]) * 16 + hexval(s[1]));
					s += 2;
				} else {
					c = 'x';
				}
				break;
			default: c = (unsigned char)e; break;
			}
		}
		snprintf(out + o, 3, "%02x", c);
		o += 2;
	}
	out[o] = 0;
}

/* One LIST_NETWORKS line "ID\tSSID\tBSSID\tFLAGS" (the SSID escaped as in SCAN_RESULTS), cut up in place: the id,
 * the SSID's bytes as hex in hex, the flags ("-" if none) in *flags. -1 for the header or a line of another shape. */
static int saved_line(char *l, char *hex, size_t n, const char **flags)
{
	char *f[4], *s = l;
	int k = 0;
	while (k < 4 && s) {
		f[k++] = s;
		s = k < 4 ? strchr(s, '\t') : NULL;
		if (s)
			*s++ = 0;
	}
	if (k < 3 || !is_uint(f[0], 6))
		return -1;
	ssid_text_to_hex(f[1], hex, n);
	*flags = k == 4 && f[3][0] ? f[3] : "-";
	return atoi(f[0]);
}

/* 1 if wpa_supplicant has network ID, 0 if not, -1 if it is not reachable */
static int network_saved(int id)
{
	char a[8192], hex[80], *save = NULL, *l;
	const char *flags;
	if (wpa("LIST_NETWORKS", a, sizeof(a)) < 0)
		return -1;
	for (l = strtok_r(a, "\n", &save); l; l = strtok_r(NULL, "\n", &save))
		if (saved_line(l, hex, sizeof(hex), &flags) == id)
			return 1;
	return 0;
}

/* --- the lease ---------------------------------------------------------------------------------------------- */

static void lease(void)
{
	char ch[512], s2[512], out[OUT_MAX];
	path(ch, sizeof(ch), CHROOT_BIN);
	path(s2, sizeof(s2), S2);
	char *argv[] = { ch, s2, "udhcpc", "-i", "wlan0", "-n", "-q", "-t", "5", "-T", "3", "-s", LEASE_SCRIPT, NULL };
	int rc = run(argv, out, sizeof(out), LEASE_MAX_S);
	say("lease: udhcpc rc %d", rc);
}

/* Once a second while a lease is pending: associated -> the lease; past the wait -> given up. */
static void lease_tick(void)
{
	char a[2048];
	if (!g.lease_until)
		return;
	if (time(NULL) > g.lease_until) {
		say("lease: not associated within %d s; no lease taken", ASSOC_WAIT_S);
		g.lease_until = 0;
		return;
	}
	if (wpa("STATUS", a, sizeof(a)) == 0 && strstr(a, "\nwpa_state=COMPLETED\n")) {
		g.lease_until = 0;
		lease();
	}
}

/* --- verbs -------------------------------------------------------------------------------------------------- */

static int read_line(const char *rel, char *out, size_t n)
{
	char p[512];
	FILE *f;
	path(p, sizeof(p), rel);
	out[0] = 0;
	f = fopen(p, "re");
	if (!f)
		return -1;
	if (!fgets(out, (int)n, f))
		out[0] = 0;
	fclose(f);
	out[strcspn(out, "\n")] = 0;
	return out[0] ? 0 : -1;
}

static int v_vol(struct client *c, char **w, int nw)
{
	char bin[512], out[OUT_MAX];
	char *argv[5] = { bin, NULL, NULL, NULL, NULL };
	int i = 1, rc;

	path(bin, sizeof(bin), VOL_BIN);
	if (nw < 2)
		return reply(c, "err usage: vol get|up|down [OUT] | vol set DB [OUT]");
	if (!strcmp(w[1], "get") || !strcmp(w[1], "up") || !strcmp(w[1], "down")) {
		argv[i++] = w[1];
	} else if (!strcmp(w[1], "set") && nw >= 3 && is_db(w[2])) {
		argv[i++] = w[1];
		argv[i++] = w[2];
	} else {
		return reply(c, "err usage: vol get|up|down [OUT] | vol set DB [OUT]");
	}
	if (nw > i) {
		if (nw > i + 1 || (strcmp(w[i], "headphone") && strcmp(w[i], "speaker")))
			return reply(c, "err output: headphone or speaker");
		argv[i] = w[i];
	}
	rc = run(argv, out, sizeof(out), RUN_MAX_S);
	reply_lines(c, "vol", out);
	return rc == 0 ? reply(c, "ok") : reply(c, "err oqvr-vol rc %d", rc);
}

static int client_cmd(struct client *c, const char *verb, const char *arg)
{
	char bin[512], out[OUT_MAX];
	char *argv[4] = { bin, (char *)verb, (char *)arg, NULL };
	int rc;
	path(bin, sizeof(bin), CLIENT_BIN);
	rc = run(argv, out, sizeof(out), RUN_MAX_S);
	reply_lines(c, "app", out);
	return rc == 0 ? reply(c, "ok") : reply(c, "err oqvr-client rc %d", rc);
}

static int v_app(struct client *c, char **w, int nw)
{
	char lobby[512];
	if (nw == 2 && !strcmp(w[1], "list")) {
		reply(c, "app lobby");
		return reply(c, "ok");
	}
	if (nw == 2 && !strcmp(w[1], "status"))
		return client_cmd(c, "status", NULL);
	if (nw == 2 && !strcmp(w[1], "stop"))
		return client_cmd(c, "stop", "menu");
	if (nw == 3 && !strcmp(w[1], "launch")) {
		if (strcmp(w[2], "lobby"))
			return reply(c, "err no app %s", w[2]);
		path(lobby, sizeof(lobby), LOBBY_CMD);
		return client_cmd(c, "start", lobby);
	}
	return reply(c, "err usage: app list|status|stop|launch NAME");
}

static int v_sleep(struct client *c)
{
	char st[256], p[512];
	int fd;
	if (read_line(SLEEP_DIR "/state", st, sizeof(st)) < 0)
		return reply(c, "err the sleep daemon does not run");
	if (strncmp(st, "state=awake ", 12) || strstr(st, "mode=observe"))
		return reply(c, "err the sleep daemon is not awake and active (%s)", st);
	path(p, sizeof(p), SLEEP_DIR "/request");
	fd = open(p, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0600);
	if (fd < 0 || write(fd, "sleep\n", 6) != 6) {
		if (fd >= 0)
			close(fd);
		return reply(c, "err request: %s", strerror(errno));
	}
	close(fd);
	say("sleep requested");
	return reply(c, "ok sleep requested");
}

static int v_return(struct client *c)
{
	char p[512];
	int fd;
	path(p, sizeof(p), RETURN_FILE);
	fd = open(p, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0644);
	if (fd < 0 && errno != EEXIST)
		return reply(c, "err return request: %s", strerror(errno));
	if (fd >= 0) {
		if (write(fd, "menu\n", 5) != 5) {
			/* the file's existence is the request */
		}
		close(fd);
	}
	say("return to Android requested");
	return reply(c, "ok return requested");
}

static const char *const WPA_KEYS[] = { "wpa_state=", "ssid=", "id=", "ip_address=", "key_mgmt=", "freq=", NULL };

static void wifi_status(struct client *c)
{
	char a[2048], *save = NULL, *l;
	int k;
	if (wpa("STATUS", a, sizeof(a)) < 0) {
		reply(c, "wifi none");
		return;
	}
	for (l = strtok_r(a, "\n", &save); l; l = strtok_r(NULL, "\n", &save))
		for (k = 0; WPA_KEYS[k]; k++)
			if (!strncmp(l, WPA_KEYS[k], strlen(WPA_KEYS[k])))
				reply(c, "wifi %s", l);
}

static int v_wifi(struct client *c, char **w, int nw)
{
	char a[8192], cmd[256];
	if (nw == 2 && !strcmp(w[1], "status")) {
		wifi_status(c);
		return reply(c, "ok");
	}
	if (nw == 2 && !strcmp(w[1], "list")) {
		char *save = NULL, *l;
		if (wpa("SCAN_RESULTS", a, sizeof(a)) < 0)
			return reply(c, "err wpa_supplicant not reachable");
		for (l = strtok_r(a, "\n", &save); l; l = strtok_r(NULL, "\n", &save)) {
			/* bssid, frequency, signal level, flags, ssid (tab-separated; the SSID is escaped, no tab) */
			char *f[5], *s = l, hex[80];
			int k = 0;
			if (!strncmp(l, "bssid", 5))
				continue;
			while (k < 5 && s) {
				f[k++] = s;
				s = k < 5 ? strchr(s, '\t') : NULL;
				if (s)
					*s++ = 0;
			}
			if (k < 4)
				continue;
			ssid_text_to_hex(k == 5 ? f[4] : "", hex, sizeof(hex));
			reply(c, "net %s %s %s %s %s", f[0], f[1], f[2], f[3], hex[0] ? hex : "-");
		}
		return reply(c, "ok");
	}
	if (nw == 2 && !strcmp(w[1], "saved")) {
		char *save = NULL, *l, hex[80];
		const char *flags;
		int id;
		if (wpa("LIST_NETWORKS", a, sizeof(a)) < 0)
			return reply(c, "err wpa_supplicant not reachable");
		for (l = strtok_r(a, "\n", &save); l; l = strtok_r(NULL, "\n", &save))
			if ((id = saved_line(l, hex, sizeof(hex), &flags)) >= 0)
				reply(c, "saved %d %s %s", id, hex[0] ? hex : "-", flags);
		return reply(c, "ok");
	}
	if (nw == 3 && !strcmp(w[1], "forget")) {
		int id, k, have;
		if (!is_uint(w[2], 6))
			return reply(c, "err usage: wifi forget ID");
		id = atoi(w[2]);
		have = network_saved(id);
		if (have < 0)
			return reply(c, "err wpa_supplicant not reachable");
		if (!have)
			return reply(c, "err no network %d", id);
		snprintf(cmd, sizeof(cmd), "REMOVE_NETWORK %d", id);
		if (wpa_ok(cmd) < 0)
			return reply(c, "err remove refused");
		for (k = 0; k < g.n_added && g.added[k] != id; k++)
			;
		if (k < g.n_added)
			g.added[k] = g.added[--g.n_added];
		if (g.wifi) {
			wpa_ok("ENABLE_NETWORK all");
			g.lease_until = time(NULL) + ASSOC_WAIT_S;
		}
		say("wifi forget: network %d removed from wpa_supplicant's memory%s", id,
		    g.wifi ? "; the others enabled, the lease after association" : "");
		return reply(c, "ok");
	}
	if (!g.wifi)
		return reply(c, "err the Wi-Fi changes are off (--wifi)");
	if (nw == 2 && !strcmp(w[1], "scan")) {
		say("wifi scan");
		return reply(c, wpa_ok("SCAN") == 0 ? "ok" : "err scan refused");
	}
	if ((nw == 3 || nw == 4) && !strcmp(w[1], "connect")) {
		char ssid[72], psk[64], big[160];
		int id;
		if (ssid_hex(w[2], ssid, sizeof(ssid)) < 0)
			return reply(c, "err ssid: 1-32 bytes in hex");
		if (nw == 4 && psk_from_hex(w[3], psk) < 0)
			return reply(c, "err passphrase: 8-63 printable characters, in hex");
		if (g.n_added >= ADDED_MAX)
			return reply(c, "err %d networks added already: forget one first", ADDED_MAX);
		int got = wpa("ADD_NETWORK", a, sizeof(a));
		a[strcspn(a, "\n")] = 0;
		if (got < 0 || !is_uint(a, 6)) {
			if (nw == 4)
				wipe(psk, sizeof(psk));
			return reply(c, "err add_network refused");
		}
		id = atoi(a);
		say("wifi connect: network %d, ssid %s, %s", id, ssid, nw == 4 ? "with a passphrase" : "open");
		snprintf(cmd, sizeof(cmd), "SET_NETWORK %d ssid %s", id, ssid);
		int bad = wpa_ok(cmd);
		if (!bad && nw == 4) {
			snprintf(big, sizeof(big), "SET_NETWORK %d psk \"%s\"", id, psk);
			bad = wpa_ok(big);
			wipe(big, sizeof(big));
		} else if (!bad) {
			snprintf(cmd, sizeof(cmd), "SET_NETWORK %d key_mgmt NONE", id);
			bad = wpa_ok(cmd);
		}
		if (nw == 4)
			wipe(psk, sizeof(psk));
		if (!bad) {
			snprintf(cmd, sizeof(cmd), "SELECT_NETWORK %d", id);
			bad = wpa_ok(cmd);
		}
		if (bad) {
			snprintf(cmd, sizeof(cmd), "REMOVE_NETWORK %d", id);
			wpa_ok(cmd);
			wpa_ok("ENABLE_NETWORK all");
			say("wifi connect: network %d refused; removed", id);
			return reply(c, "err wpa_supplicant refused the network");
		}
		g.added[g.n_added++] = id;
		g.lease_until = time(NULL) + ASSOC_WAIT_S;
		return reply(c, "ok id %d", id);
	}
	return reply(c, "err usage: wifi status|list|saved|forget ID|scan|connect SSIDHEX [PSKHEX]");
}

/* The "volume ..." line of the handoff's status TEXT (after the word, printable only) into out; "" if none */
static void volume_line(const char *text, char *out, size_t n)
{
	const char *l = text;
	out[0] = 0;
	while (l && *l) {
		if (!strncmp(l, "volume ", 7)) {
			size_t k = 0;
			for (l += 7; *l && *l != '\n' && k + 1 < n; l++)
				out[k++] = (*l >= 0x20 && *l < 0x7f) ? *l : '?';
			out[k] = 0;
			return;
		}
		l = strchr(l, '\n');
		if (l)
			l++;
	}
}

/* Where DEV is mounted, from the mount table TEXT (the first mount point, printable only), into out; "" if not */
static void mount_point(const char *text, const char *dev, char *out, size_t n)
{
	size_t dl = strlen(dev);
	const char *l = text;
	out[0] = 0;
	while (l && *l) {
		if (!strncmp(l, dev, dl) && l[dl] == ' ') {
			size_t k = 0;
			for (l += dl + 1; *l && *l != ' ' && *l != '\n' && k + 1 < n; l++)
				out[k++] = (*l >= 0x20 && *l < 0x7f) ? *l : '?';
			out[k] = 0;
			return;
		}
		l = strchr(l, '\n');
		if (l)
			l++;
	}
}

/* The read-write volume's state: reads only */
static void volume_status(struct client *c)
{
	static char mounts[65536];
	char p[512], text[4096], line[256], mnt[256];
	FILE *f;
	size_t got;
	path(p, sizeof(p), HANDOFF_STATUS);
	f = fopen(p, "re");
	if (!f) {
		reply(c, "volume none (no userdata handoff)");
		return;
	}
	got = fread(text, 1, sizeof(text) - 1, f);
	fclose(f);
	text[got] = 0;
	volume_line(text, line, sizeof(line));
	if (!line[0]) {
		reply(c, "volume none (no volume line)");
		return;
	}
	path(p, sizeof(p), MOUNTS);
	mnt[0] = 0;
	f = fopen(p, "re");
	if (f) {
		got = fread(mounts, 1, sizeof(mounts) - 1, f);
		fclose(f);
		mounts[got] = 0;
		mount_point(mounts, VOL_DEV, mnt, sizeof(mnt));
	}
	if (mnt[0])
		reply(c, "volume %s; mounted on %s", line, mnt);
	else
		reply(c, "volume %s; not mounted", line);
}

/* --- Bluetooth ------------------------------------------------------------------------------------------------ */

/* off, query-only or full, from sysfs: reads only */
static const char *bt_mode(void)
{
	char p[512], l[16];
	struct stat st;
	if (read_line(BT_QUERY_ONLY, l, sizeof(l)) == 0 && l[0] == 'Y')
		return "query-only";
	path(p, sizeof(p), BT_HCI);
	return lstat(p, &st) == 0 ? "full" : "off";
}

/* A device address AA:BB:CC:DD:EE:FF at s, ended by a blank or the string's end, upper-cased into out (18 bytes) */
static int bdaddr(const char *s, char *out)
{
	int i;
	for (i = 0; i < 17; i++) {
		if (i % 3 == 2 ? s[i] != ':' : hexval(s[i]) < 0)
			return -1;
		out[i] = (char)(s[i] >= 'a' && s[i] <= 'f' ? s[i] - 'a' + 'A' : s[i]);
	}
	out[17] = 0;
	return s[17] == 0 || s[17] == ' ' ? 0 : -1;
}

struct btdev {
	char addr[18];
	char name[49];
	int paired, connected;
};

/* The "Device ADDR NAME" lines of bluetoothctl's TEXT (a line may start with terminal control sequences; event lines
 * such as "[CHG] Device ..." are not device lines) merged into devs (n so far, at most BT_DEVS_MAX); with which 1
 * they are paired, 2 connected. The new count. */
static int bt_devices(char *text, struct btdev *devs, int n, int which)
{
	char *save = NULL, *l;
	for (l = strtok_r(text, "\n", &save); l; l = strtok_r(NULL, "\n", &save)) {
		char addr[18];
		int k;
		while (*l == '\r' || *l == 27) {
			if (*l++ == 27 && *l == '[') {
				for (l++; (*l >= '0' && *l <= '9') || *l == ';'; l++)
					;
				if (*l)
					l++;
			}
		}
		if (strncmp(l, "Device ", 7) || bdaddr(l + 7, addr) < 0)
			continue;
		for (k = 0; k < n && strcmp(devs[k].addr, addr); k++)
			;
		if (k == n) {
			if (n == BT_DEVS_MAX)
				continue;
			memset(&devs[n], 0, sizeof(devs[n]));
			memcpy(devs[n].addr, addr, sizeof(addr));
			const char *s = l + 7 + 17;
			size_t m = 0;
			if (*s == ' ')
				s++;
			for (; *s && *s != '\r' && m + 1 < sizeof(devs[n].name); s++)
				devs[n].name[m++] = (*s >= 0x20 && *s < 0x7f) ? *s : '?';
			n++;
		}
		if (which == 1)
			devs[k].paired = 1;
		else if (which == 2)
			devs[k].connected = 1;
	}
	return n;
}

/* bluetoothctl with up to four arguments (the first NULL ends them) in the image's root; as run() */
static int btctl(char *out, size_t n, int max_s, const char *a1, const char *a2, const char *a3, const char *a4)
{
	char ch[512], s2[512];
	path(ch, sizeof(ch), CHROOT_BIN);
	path(s2, sizeof(s2), S2);
	char *argv[] = { ch, s2, "bluetoothctl", (char *)a1, (char *)a2, (char *)a3, (char *)a4, NULL };
	return run(argv, out, n, max_s);
}

static int v_bt(struct client *c, char **w, int nw)
{
	static const char *const which[3] = { NULL, "Paired", "Connected" };
	const char *mode = bt_mode(), *verb = nw == 3 ? w[1] : "";
	char out[OUT_MAX], addr[18], secs[8];
	struct btdev devs[BT_DEVS_MAX];
	int rc = 0, n = 0, k;

	if (nw == 2 && !strcmp(w[1], "list")) {
		if (strcmp(mode, "full"))
			return reply(c, "err Bluetooth is %s, not in full mode", mode);
		for (k = 0; k < 3; k++) {
			rc = btctl(out, sizeof(out), RUN_MAX_S, "devices", which[k], NULL, NULL);
			if (rc != 0)
				return reply(c, "err bluetoothctl rc %d", rc);
			n = bt_devices(out, devs, n, k);
		}
		for (k = 0; k < n; k++)
			reply(c, "dev %s %s %s", devs[k].addr,
			      devs[k].connected ? "connected" : devs[k].paired ? "paired" : "seen",
			      devs[k].name[0] ? devs[k].name : "-");
		return reply(c, "ok");
	}
	int scan = nw == 2 && !strcmp(w[1], "scan");
	if (!scan && !(nw == 3 && (!strcmp(verb, "pair") || !strcmp(verb, "connect") || !strcmp(verb, "disconnect") ||
				   !strcmp(verb, "forget")) && bdaddr(w[2], addr) == 0))
		return reply(c, "err usage: bt list|scan|pair ADDR|connect ADDR|disconnect ADDR|forget ADDR");
	if (!g.bt)
		return reply(c, "err the Bluetooth actions are off (--bt)");
	if (strcmp(mode, "full"))
		return reply(c, "err Bluetooth is %s, not in full mode", mode);
	if (scan) {
		snprintf(secs, sizeof(secs), "%d", BT_SCAN_S);
		rc = btctl(out, sizeof(out), BT_SCAN_S + 5, "--timeout", secs, "scan", "on");
		say("bt scan: rc %d", rc);
	} else {
		if (!strcmp(verb, "pair")) {
			rc = btctl(out, sizeof(out), BT_MAX_S, "--agent", "NoInputNoOutput", "pair", addr);
			if (rc == 0)
				rc = btctl(out, sizeof(out), RUN_MAX_S, "trust", addr, NULL, NULL);
		} else if (!strcmp(verb, "connect")) {
			rc = btctl(out, sizeof(out), BT_MAX_S, "connect", addr, NULL, NULL);
		} else if (!strcmp(verb, "disconnect")) {
			rc = btctl(out, sizeof(out), BT_MAX_S, "disconnect", addr, NULL, NULL);
		} else {
			rc = btctl(out, sizeof(out), RUN_MAX_S, "remove", addr, NULL, NULL);
		}
		say("bt %s %s: rc %d", verb, addr, rc);
	}
	return rc == 0 ? reply(c, "ok") : reply(c, "err bluetoothctl rc %d", rc);
}

static void v_status(struct client *c)
{
	char l[512], bin[512], out[OUT_MAX];
	reply(c, "monitor %s", read_line(STATE_FILE, l, sizeof(l)) == 0 ? l : "none");
	path(bin, sizeof(bin), CLIENT_BIN);
	char *ca[] = { bin, "status", NULL };
	run(ca, out, sizeof(out), RUN_MAX_S);
	out[strcspn(out, "\n")] = 0;
	reply(c, "client %s", out[0] ? out : "?");
	path(bin, sizeof(bin), VOL_BIN);
	char *va[] = { bin, "get", NULL };
	run(va, out, sizeof(out), RUN_MAX_S);
	out[strcspn(out, "\n")] = 0;
	reply(c, "vol %s", out[0] ? out : "?");
	volume_status(c);
	reply(c, "bt mode %s", bt_mode());
	wifi_status(c);
	reply(c, "ok");
}

static void watch_tick(int force_fd)
{
	char l[512];
	int k;
	if (read_line(STATE_FILE, l, sizeof(l)) < 0)
		snprintf(l, sizeof(l), "none");
	int changed = strcmp(l, g.state) != 0;
	if (changed)
		snprintf(g.state, sizeof(g.state), "%s", l);
	for (k = 0; k < CLIENTS_MAX; k++) {
		struct client *c = &g.cl[k];
		if (c->fd >= 0 && c->watch && (changed || c->fd == force_fd))
			reply(c, "state %s", g.state);
	}
}

static void menu_push(int force_fd)
{
	int k;
	for (k = 0; k < CLIENTS_MAX; k++) {
		struct client *c = &g.cl[k];
		if (c->fd >= 0 && c->watch && (force_fd < 0 || c->fd == force_fd))
			reply(c, "menu %s", g.menu_open ? "open" : "closed");
	}
}

static int v_menu(struct client *c, char **w, int nw)
{
	int open;
	if (nw == 1)
		return reply(c, "menu %s", g.menu_open ? "open" : "closed"), reply(c, "ok");
	if (nw != 2)
		return reply(c, "err usage: menu [open|close|toggle]");
	if (!strcmp(w[1], "open"))
		open = 1;
	else if (!strcmp(w[1], "close"))
		open = 0;
	else if (!strcmp(w[1], "toggle"))
		open = !g.menu_open;
	else
		return reply(c, "err usage: menu [open|close|toggle]");
	if (open != g.menu_open) {
		g.menu_open = open;
		say("system menu %s", open ? "open" : "closed");
		menu_push(-1);
	}
	return reply(c, "ok menu %s", g.menu_open ? "open" : "closed");
}

static int handle(struct client *c, char *line)
{
	char *w[6];
	int nw = 0;
	size_t i, n = strlen(line);

	/* printable ASCII words, single spaces */
	for (i = 0; i < n; i++)
		if ((unsigned char)line[i] < 0x20 || (unsigned char)line[i] > 0x7e)
			return reply(c, "err a request is printable ASCII");
	if (n == 0 || line[0] == ' ' || line[n - 1] == ' ' || strstr(line, "  "))
		return reply(c, "err words separated by single spaces");
	for (char *s = line;;) {
		if (nw == 6)
			return reply(c, "err too many words");
		w[nw++] = s;
		s = strchr(s, ' ');
		if (!s)
			break;
		*s++ = 0;
	}
	if (strcmp(w[0], "wifi") || nw < 2 || strcmp(w[1], "connect"))
		say("request: %s%s%s", w[0], nw > 1 ? " " : "", nw > 1 ? w[1] : "");

	if (!strcmp(w[0], "ping") && nw == 1)
		reply(c, "ok oqvr-menud 1");
	else if (!strcmp(w[0], "help") && nw == 1) {
		reply(c, "verbs ping help status warn watch menu vol app sleep return wifi bt");
		reply(c, "ok");
	} else if (!strcmp(w[0], "status") && nw == 1)
		v_status(c);
	else if (!strcmp(w[0], "warn") && nw == 1) {
		char l[512];
		reply(c, "monitor %s", read_line(STATE_FILE, l, sizeof(l)) == 0 ? l : "none");
		reply(c, "ok");
	} else if (!strcmp(w[0], "watch") && nw == 1) {
		c->watch = 1;
		reply(c, "ok watching");
		watch_tick(c->fd);
		menu_push(c->fd);
	} else if (!strcmp(w[0], "menu"))
		v_menu(c, w, nw);
	else if (!strcmp(w[0], "vol"))
		v_vol(c, w, nw);
	else if (!strcmp(w[0], "app"))
		v_app(c, w, nw);
	else if (!strcmp(w[0], "sleep") && nw == 1)
		v_sleep(c);
	else if (!strcmp(w[0], "return") && nw == 1)
		v_return(c);
	else if (!strcmp(w[0], "wifi"))
		v_wifi(c, w, nw);
	else if (!strcmp(w[0], "bt"))
		v_bt(c, w, nw);
	else
		reply(c, "err unknown request");
	return 0;
}

static void on_readable(struct client *c)
{
	ssize_t n = recv(c->fd, c->buf + c->len, sizeof(c->buf) - c->len, 0);
	if (n < 0 && (errno == EINTR || errno == EAGAIN))
		return;
	if (n <= 0) {
		close(c->fd);
		c->fd = -1;
		wipe(c->buf, sizeof(c->buf));
		c->len = 0;
		return;
	}
	c->len += (size_t)n;
	for (;;) {
		char *nl = memchr(c->buf, '\n', c->len);
		if (!nl)
			break;
		*nl = 0;
		size_t used = (size_t)(nl - c->buf) + 1;
		if (nl > c->buf && nl[-1] == '\r')
			nl[-1] = 0;
		handle(c, c->buf);
		if (c->fd < 0)
			break;
		memmove(c->buf, c->buf + used, c->len - used);
		wipe(c->buf + c->len - used, used);
		c->len -= used;
	}
	if (c->fd >= 0 && c->len == sizeof(c->buf)) {
		reply(c, "err line too long");
		close(c->fd);
		c->fd = -1;
	}
	if (c->fd < 0) {
		wipe(c->buf, sizeof(c->buf));
		c->len = 0;
	}
}

/* --- setup -------------------------------------------------------------------------------------------------- */

static int mkdirs(const char *p, mode_t mode)
{
	char b[512];
	snprintf(b, sizeof(b), "%s", p);
	for (char *s = b + 1; *s; s++) {
		if (*s != '/')
			continue;
		*s = 0;
		if (mkdir(b, 0755) < 0 && errno != EEXIST)
			return -1;
		*s = '/';
	}
	if (mkdir(b, mode) < 0 && errno != EEXIST)
		return -1;
	return chmod(b, mode);
}

static int listen_sock(void)
{
	struct sockaddr_un a = { .sun_family = AF_UNIX };
	struct stat st;
	char dir[512];
	int fd;

	if (strlen(g.sock) >= sizeof(a.sun_path))
		return say("socket path too long"), -1;
	snprintf(dir, sizeof(dir), "%s", g.sock);
	*strrchr(dir, '/') = 0;
	if (mkdirs(dir, 0700) < 0)
		return say("socket directory %s: %s", dir, strerror(errno)), -1;
	if (lstat(g.sock, &st) == 0) {
		if (!S_ISSOCK(st.st_mode))
			return say("%s exists and is not a socket", g.sock), -1;
		unlink(g.sock);
	}
	strcpy(a.sun_path, g.sock);
	fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (fd < 0 || bind(fd, (struct sockaddr *)&a, sizeof(a)) < 0 || chmod(g.sock, 0600) < 0 || listen(fd, 4) < 0)
		return say("socket %s: %s", g.sock, strerror(errno)), -1;
	return fd;
}

static void on_accept(int lfd)
{
	struct ucred cr;
	socklen_t l = sizeof(cr);
	/* blocking (it is read only after poll says so); a client that stops reading is dropped after 2 s */
	struct timeval tv = { .tv_sec = 2 };
	int fd = accept4(lfd, NULL, NULL, SOCK_CLOEXEC), k;
	if (fd < 0)
		return;
	setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
	if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cr, &l) < 0 || cr.uid != geteuid()) {
		say("client of uid %d refused", (int)cr.uid);
		close(fd);
		return;
	}
	for (k = 0; k < CLIENTS_MAX && g.cl[k].fd >= 0; k++)
		;
	if (k == CLIENTS_MAX) {
		static const char m[] = "err too many clients\n";
		if (send(fd, m, sizeof(m) - 1, MSG_NOSIGNAL) < 0) {
			/* closed anyway */
		}
		close(fd);
		return;
	}
	g.cl[k].fd = fd;
	g.cl[k].watch = 0;
	g.cl[k].len = 0;
}

static int selftest(void)
{
	int bad = 0;
	char s[80], p[64];
#define T(x) do { if (!(x)) { fprintf(stderr, "selftest: %s\n", #x); bad = 1; } } while (0)
	T(is_db("0") && is_db("-3") && is_db("-60") && is_db("-99"));
	T(!is_db("") && !is_db("3") && !is_db("-0") && !is_db("-100") && !is_db("-3;") && !is_db("--3"));
	T(ssid_hex("414243", s, sizeof(s)) == 3 && !strcmp(s, "414243"));
	T(ssid_hex("4A", s, sizeof(s)) == 1 && !strcmp(s, "4a"));
	T(ssid_hex("", s, sizeof(s)) < 0 && ssid_hex("4", s, sizeof(s)) < 0 && ssid_hex("zz", s, sizeof(s)) < 0);
	T(psk_from_hex("3132333435363738", p) == 8 && !strcmp(p, "12345678"));
	T(psk_from_hex("31323334353637", p) < 0);            /* 7 bytes */
	T(psk_from_hex("31323334353637380a", p) < 0);        /* a newline */
	ssid_text_to_hex("a\\x20b\\\\", s, sizeof(s));
	T(!strcmp(s, "6120625c"));
	T(is_uint("12", 6) && !is_uint("1a", 6) && !is_uint("", 6) && !is_uint("1234567", 6));
	volume_line("state done; keys wiped\nvolume read-write qkx-vol, 6144 groups\n", s, sizeof(s));
	T(!strcmp(s, "read-write qkx-vol, 6144 groups"));
	volume_line("state done\nvolume none", s, sizeof(s));
	T(!strcmp(s, "none"));
	volume_line("state done\nvolumes 2\n", s, sizeof(s));
	T(!s[0]);
	mount_point("/dev/root / ext4 rw 0 0\n" VOL_DEV " /stage2/vol ext4 rw 0 0\n", VOL_DEV, s, sizeof(s));
	T(!strcmp(s, "/stage2/vol"));
	mount_point(VOL_DEV "c /x ext4 rw 0 0\n", VOL_DEV, s, sizeof(s));
	T(!s[0]);
	{
		char a[18], l[160];
		const char *fl;
		struct btdev d[BT_DEVS_MAX];
		int n;
		T(bdaddr("aa:BB:0c:dd:ee:ff", a) == 0 && !strcmp(a, "AA:BB:0C:DD:EE:FF"));
		T(bdaddr("AA:BB:CC:DD:EE:F", a) < 0 && bdaddr("AA:BB:CC:DD:EE:FF0", a) < 0 && bdaddr("AA-BB-CC-DD-EE-FF", a) < 0);
		T(bdaddr("AA:BB:CC:DD:EE:FG", a) < 0 && bdaddr("AA:BB:CC:DD:EE:FF x", a) == 0);
		snprintf(l, sizeof(l), "Device AA:BB:CC:DD:EE:01 Head phones\n[CHG] Device AA:BB:CC:DD:EE:02 RSSI: -60\n"
			 "\r\x1b[KDevice aa:bb:cc:dd:ee:03 \x01x\nDevice AA:BB:CC:DD:EE:0 short\n");
		n = bt_devices(l, d, 0, 0);
		T(n == 2 && !strcmp(d[0].name, "Head phones") && !strcmp(d[1].addr, "AA:BB:CC:DD:EE:03") &&
		  !strcmp(d[1].name, "?x") && !d[0].paired);
		snprintf(l, sizeof(l), "Device AA:BB:CC:DD:EE:03 x\nDevice AA:BB:CC:DD:EE:04 New\n");
		n = bt_devices(l, d, n, 2);
		T(n == 3 && d[1].connected && !d[0].connected && d[2].connected && !strcmp(d[2].name, "New"));
		snprintf(l, sizeof(l), "network id / ssid / bssid / flags");
		T(saved_line(l, s, sizeof(s), &fl) < 0);
		snprintf(l, sizeof(l), "3\thome\\x20net\tany\t[CURRENT]");
		T(saved_line(l, s, sizeof(s), &fl) == 3 && !strcmp(s, "686f6d65206e6574") && !strcmp(fl, "[CURRENT]"));
		snprintf(l, sizeof(l), "0\tab\tany\t");
		T(saved_line(l, s, sizeof(s), &fl) == 0 && !strcmp(s, "6162") && !strcmp(fl, "-"));
	}
#undef T
	puts(bad ? "selftest FAILED" : "selftest ok");
	return bad;
}

int main(int argc, char **argv)
{
	const char *sock = NULL, *tr = getenv("OQVR_TEST_ROOT");
	struct sigaction sa = { .sa_handler = on_signal };
	time_t t_start = time(NULL), last_tick = 0;
	int lfd, k;

	for (k = 1; k < argc; k++) {
		const char *a = argv[k], *v = k + 1 < argc ? argv[k + 1] : NULL;
		if (!strcmp(a, "--selftest"))
			return selftest();
		else if (!strcmp(a, "--wifi"))
			g.wifi = 1;
		else if (!strcmp(a, "--bt"))
			g.bt = 1;
		else if (!strcmp(a, "--socket") && v)
			sock = v, k++;
		else if (!strcmp(a, "--log") && v)
			g.log_path = v, k++;
		else if (!strcmp(a, "--seconds") && v && is_uint(v, 6))
			g.seconds = atol(v), k++;
		else {
			fprintf(stderr, "usage: oqvr-menud [--socket PATH] [--log PATH] [--wifi] [--bt] [--seconds N] | --selftest\n");
			return 2;
		}
	}
	if (tr && *tr) {
		char m[300];
		struct stat st;
		snprintf(m, sizeof(m), "%s/OQVR_TEST_ROOT", tr);
		if (tr[0] != '/' || strlen(tr) >= sizeof(g.root) || stat(m, &st) < 0) {
			fprintf(stderr, "oqvr-menud: bad OQVR_TEST_ROOT\n");
			return 2;
		}
		snprintf(g.root, sizeof(g.root), "%s", tr);
		/* the test root reaches the programs this one runs (they use it the same way) */
		snprintf(g.test_env, sizeof(g.test_env), "OQVR_TEST_ROOT=%s", tr);
		ENV[2] = g.test_env;
	}
	if (sock)
		snprintf(g.sock, sizeof(g.sock), "%s", sock);
	else
		path(g.sock, sizeof(g.sock), SOCK_PATH);
	umask(077);
	if (g.log_path) {
		g.log_fd = open(g.log_path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
		if (g.log_fd < 0) {
			fprintf(stderr, "oqvr-menud: log %s: %s\n", g.log_path, strerror(errno));
			return 1;
		}
	}
	for (k = 0; k < CLIENTS_MAX; k++)
		g.cl[k].fd = -1;
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGINT, &sa, NULL);
	signal(SIGPIPE, SIG_IGN);
	signal(SIGHUP, SIG_IGN);
	lfd = listen_sock();
	if (lfd < 0)
		return 1;
	say("listening on %s; Wi-Fi changes %s, Bluetooth actions %s", g.sock, g.wifi ? "on" : "off", g.bt ? "on" : "off");
	while (!g_stop) {
		struct pollfd pf[CLIENTS_MAX + 1];
		int idx[CLIENTS_MAX + 1], n = 0;
		time_t now = time(NULL);

		if (g.seconds && now - t_start >= g.seconds)
			break;
		if (now != last_tick) {
			last_tick = now;
			watch_tick(-1);
			lease_tick();
		}
		pf[n].fd = lfd;
		pf[n].events = POLLIN;
		idx[n++] = -1;
		for (k = 0; k < CLIENTS_MAX; k++)
			if (g.cl[k].fd >= 0) {
				pf[n].fd = g.cl[k].fd;
				pf[n].events = POLLIN;
				idx[n++] = k;
			}
		int r = poll(pf, (nfds_t)n, 250);
		if (r <= 0)
			continue;
		for (k = 0; k < n; k++) {
			if (!(pf[k].revents & (POLLIN | POLLHUP | POLLERR)))
				continue;
			if (idx[k] < 0)
				on_accept(lfd);
			else if (g.cl[idx[k]].fd >= 0)
				on_readable(&g.cl[idx[k]]);
		}
	}
	for (k = 0; k < CLIENTS_MAX; k++)
		if (g.cl[k].fd >= 0)
			close(g.cl[k].fd);
	close(lfd);
	unlink(g.sock);
	say("exit");
	return 0;
}
