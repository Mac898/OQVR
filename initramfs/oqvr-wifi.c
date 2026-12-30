// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * oqvr-wifi: wlan0's networks through NetworkManager's D-Bus interface, for the menus' backend (oqvr-menud runs it for
 * its wifi verbs), the bring-up (oqvr-bringup net) and a shell. Root only: NetworkManager takes changes from root alone.
 *
 *   oqvr-wifi status     "wifi wpa_state=STATE", and once a network is in use ssid=, key_mgmt=, freq=, ip_address=,
 *                        ip6_address= (the names wpa_supplicant's STATUS has: the menus know them; STATE is COMPLETED
 *                        when connected, else words). "wifi none": NetworkManager does not run or has no wlan0
 *   oqvr-wifi list       what the last scan saw: "net BSSID FREQ SIGNAL FLAGS SSIDHEX"
 *   oqvr-wifi saved      the saved networks: "saved ID SSIDHEX FLAGS" (FLAGS: [CURRENT] or "-")
 *   oqvr-wifi scan       asks for a scan; the menus read the list again by themselves
 *   oqvr-wifi connect    one line on standard input, never an argument (every program can read those):
 *                          SSIDHEX                            an open network, or a saved one
 *                          SSIDHEX PASSHEX                    WPA2 or WPA3 with a password, whichever the network has
 *                          SSIDHEX peap|ttls USERHEX PASSHEX SERVER
 *                                                             enterprise (PEAP with MSCHAPv2, TTLS with PAP). SERVER is
 *                                                             the name its server's certificate must have, or end in,
 *                                                             and one of the image's certificate authorities must have
 *                                                             signed it: a password is never sent to a server that
 *                                                             nobody vouches for
 *                        Answers once the network is in use, or with the reason (one whose addresses overlap the USB
 *                        link's is left again and not saved). A new network is saved only when it has
 *                        taken the password; one that does not leaves nothing behind
 *   oqvr-wifi forget ID  a saved network and its password deleted
 *   oqvr-wifi import FILE   the network the app took from Android (the app's one-network wpa_supplicant.conf: its name
 *                        and derived key). Added, or its key brought up to date where an earlier import made it; a
 *                        network of that name saved in Linux stays as it is
 *   oqvr-wifi lease      "lease A.B.C.D/N GATEWAY|none", "lease none", or "lease refused A.B.C.D/N" once for a network
 *                        whose addresses overlap the USB link's (10.42.0.0/24): it is left, or the PC on the cable could
 *                        no longer be reached
 *   oqvr-wifi --selftest
 *
 * Each ends in a line "ok [TEXT]" or "err TEXT" (lease: none on success) and exits 0 or 1.
 * A password is in this program's input, its one message to NetworkManager and NetworkManager's own file of that network
 * (root's alone); never in an argument, an answer or a log. Passwords here are wiped after use.
 */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <systemd/sd-bus.h>
#include <time.h>
#include <unistd.h>

#define NM "org.freedesktop.NetworkManager"
#define NM_PATH "/org/freedesktop/NetworkManager"
#define NM_DEVICE NM ".Device"
#define NM_WIRELESS NM ".Device.Wireless"
#define NM_AP NM ".AccessPoint"
#define NM_ACTIVE NM ".Connection.Active"
#define NM_IP4 NM ".IP4Config"
#define NM_DHCP4 NM ".DHCP4Config"
#define NM_IP6 NM ".IP6Config"
#define NM_SETTINGS NM ".Settings"
#define NM_SETTINGS_PATH NM_PATH "/Settings"
#define NM_CONNECTION NM ".Settings.Connection"
#define IFACE "wlan0"
#define CALL_S 5
/* The menus wait 60 s for an answer. Joining takes up to 25 s to associate and as long again for an address. */
#define JOIN_S 44
/* How long the radio may take before that */
#define READY_S 10
#define ALL_S 57
/* How long an address may still take once NetworkManager calls the network connected */
#define IPV4_S 10
#define NETS_MAX 64
#define SAVED_MAX 128
/* NetworkManager's mark on a network that `import` made (a "user" setting, which it keeps and does not read) */
#define MARK_KEY "org.openquestvr.imported"

/* NMDeviceState, NMDeviceStateReason */
enum { ST_UNAVAILABLE = 20, ST_DISCONNECTED = 30, ST_PREPARE = 40, ST_IP_CONFIG = 70, ST_ACTIVATED = 100, ST_DEACTIVATING = 110, ST_FAILED = 120 };
/* NM80211ApSecurityFlags, NM80211ApFlags */
enum { KEY_PSK = 0x100, KEY_8021X = 0x200, KEY_SAE = 0x400, KEY_OWE = 0x800, KEY_OWE_TM = 0x1000, KEY_SUITE_B = 0x2000 };
enum { AP_PRIVACY = 0x1 };
/* What a network asks for */
enum { NEED_NOTHING = 1, NEED_PASSWORD = 2, NEED_USER = 4, NEED_WEP = 8 };

struct ap {
	char path[128], bssid[24];
	unsigned char ssid[32];
	int ssid_len;
	uint32_t flags, wpa, rsn, freq;
	uint8_t strength;
};

struct saved {
	char path[128];
	unsigned char ssid[32];
	int ssid_len;
	int imported;
};

static struct {
	sd_bus *bus;
	char dev[128];
	/* a join under way */
	int seen;                /* a scan saw the network */
	int failed;           /* the device said that it failed */
	uint32_t reason;
} g;

static int err(const char *text)
{
	printf("err %s\n", text);
	return 1;
}

static void on_alarm(int sig)
{
	static const char m[] = "err NetworkManager did not answer in time\n";
	(void)sig;
	if (write(1, m, sizeof(m) - 1) < 0) {
		/* nobody listens any more */
	}
	_exit(1);
}

/* --- words ------------------------------------------------------------------------------------------------- */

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

/* Hex s into out: min to max bytes, their number, or -1 for another shape. */
static int unhex(const char *s, unsigned char *out, int min, int max)
{
	size_t l = strlen(s);
	int n = (int)(l / 2), i;
	if (l % 2 || l > (size_t)max * 2 || n < min)
		return -1;
	for (i = 0; i < n; i++) {
		int a = hexval(s[2 * i]), b = hexval(s[2 * i + 1]);
		if (a < 0 || b < 0)
			return -1;
		out[i] = (unsigned char)(a * 16 + b);
	}
	return n;
}

static void tohex(const unsigned char *b, int n, char *out)
{
	int i;
	out[0] = 0;
	for (i = 0; i < n; i++)
		snprintf(out + 2 * i, 3, "%02x", b[i]);
}

/* A name as wpa_supplicant's STATUS prints it: printable ASCII as is, any other byte as \xNN. */
static void escaped(const unsigned char *b, int n, char *out)
{
	int i;
	*out = 0;
	for (i = 0; i < n; i++)
		if (b[i] == '\\')
			out = stpcpy(out, "\\\\");
		else if (b[i] >= 0x20 && b[i] < 0x7f)
			*out++ = (char)b[i], *out = 0;
		else
			out += sprintf(out, "\\x%02x", b[i]);
}

/* A password or user name in hex as text: printable ASCII only (WPA's own rule for a password). */
static int text_from_hex(const char *hex, char *out, int min, int max)
{
	int n = unhex(hex, (unsigned char *)out, min, max), i;
	for (i = 0; i < n; i++)
		if ((unsigned char)out[i] < 0x20 || (unsigned char)out[i] > 0x7e)
			n = -1;
	out[n < 0 ? 0 : n] = 0;
	return n;
}

/* A server's name: letters, digits, dots and dashes, with a dot inside. */
static int is_server(const char *s)
{
	size_t n = strlen(s);
	const char *dot = strchr(s, '.');
	return n >= 3 && n <= 200 && strspn(s, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-") == n &&
	       dot && dot != s && s[n - 1] != '.' && s[0] != '-';
}

/* Does A/N overlap the USB link's 10.42.0.0/24? */
static int overlaps_usb(uint32_t a, unsigned n)
{
	unsigned m = n < 24 ? n : 24;
	uint32_t mask = m ? 0xffffffffu << (32 - m) : 0;
	return (a & mask) == (0x0a2a0000u & mask);
}

/* NetworkManager's 0 to 100 back to about the dBm it came from. */
static int dbm(int strength) { return -100 + strength * 60 / 100; }

static int needs(const struct ap *a)
{
	uint32_t k = a->wpa | a->rsn;
	int n = 0;
	if (k & (KEY_PSK | KEY_SAE))
		n |= NEED_PASSWORD;
	if (k & (KEY_8021X | KEY_SUITE_B))
		n |= NEED_USER;
	if (n)
		return n;
	return !k && (a->flags & AP_PRIVACY) ? NEED_WEP : NEED_NOTHING;
}

/* The flags as wpa_supplicant's SCAN_RESULTS has them, near enough for the menus and a reader. */
static void flags_text(const struct ap *a, char *out, size_t n)
{
	snprintf(out, n, "%s%s%s%s%s%s[ESS]", a->wpa & KEY_PSK ? "[WPA-PSK]" : "", a->rsn & KEY_PSK ? "[WPA2-PSK]" : "",
		 a->rsn & KEY_SAE ? "[WPA3-SAE]" : "", (a->rsn | a->wpa) & (KEY_8021X | KEY_SUITE_B) ? "[WPA2-EAP]" : "",
		 a->rsn & (KEY_OWE | KEY_OWE_TM) ? "[OWE]" : "", needs(a) == NEED_WEP ? "[WEP]" : "");
}

/* --- NetworkManager ----------------------------------------------------------------------------------------- */

static int prop_u(const char *path, const char *iface, const char *name, uint32_t *v)
{
	return sd_bus_get_property_trivial(g.bus, NM, path, iface, name, NULL, 'u', v);
}

/* An object path property, "/" when it cannot be read */
static void prop_o(const char *path, const char *iface, const char *name, char *out, size_t n)
{
	sd_bus_message *m = NULL;
	const char *o = NULL;
	snprintf(out, n, "/");
	if (sd_bus_get_property(g.bus, NM, path, iface, name, NULL, &m, "o") >= 0 && sd_bus_message_read(m, "o", &o) > 0)
		snprintf(out, n, "%s", o);
	sd_bus_message_unref(m);
}

/* 0 with wlan0's device in g.dev; -1 when NetworkManager does not run or does not have it. */
static int nm_open(void)
{
	sd_bus_message *m = NULL;
	const char *o = NULL;
	int rc = -1;

	if (!g.bus) {
		if (sd_bus_open_system(&g.bus) < 0)
			return -1;
		sd_bus_set_method_call_timeout(g.bus, CALL_S * 1000000ull);
	}
	/* never started by a question */
	if (sd_bus_get_name_creds(g.bus, NM, 0, NULL) < 0)
		return -1;
	if (sd_bus_call_method(g.bus, NM, NM_PATH, NM, "GetDeviceByIpIface", NULL, &m, "s", IFACE) >= 0 &&
	    sd_bus_message_read(m, "o", &o) > 0) {
		snprintf(g.dev, sizeof(g.dev), "%s", o);
		rc = 0;
	}
	sd_bus_message_unref(m);
	return rc;
}

/* An "ay" (a network's name) at the message's place, at most 32 bytes: its length, -1 for anything else */
static int read_ssid(sd_bus_message *m, unsigned char *out)
{
	const void *p;
	size_t n;
	if (sd_bus_message_read_array(m, 'y', &p, &n) < 0 || n > 32)
		return -1;
	memcpy(out, p, n);
	return (int)n;
}

static int read_ap(const char *path, struct ap *a)
{
	sd_bus_message *m = NULL;
	const char *k, *s;
	int r;

	memset(a, 0, sizeof(*a));
	snprintf(a->path, sizeof(a->path), "%s", path);
	r = sd_bus_call_method(g.bus, NM, path, "org.freedesktop.DBus.Properties", "GetAll", NULL, &m, "s", NM_AP);
	if (r < 0)
		return -1;
	r = sd_bus_message_enter_container(m, 'a', "{sv}");
	while (r >= 0 && (r = sd_bus_message_enter_container(m, 'e', "sv")) > 0) {
		if ((r = sd_bus_message_read(m, "s", &k)) < 0)
			break;
		if (!strcmp(k, "Ssid")) {
			if ((r = sd_bus_message_enter_container(m, 'v', "ay")) < 0)
				break;
			a->ssid_len = read_ssid(m, a->ssid);
			r = sd_bus_message_exit_container(m);
		} else if (!strcmp(k, "Flags"))
			r = sd_bus_message_read(m, "v", "u", &a->flags);
		else if (!strcmp(k, "WpaFlags"))
			r = sd_bus_message_read(m, "v", "u", &a->wpa);
		else if (!strcmp(k, "RsnFlags"))
			r = sd_bus_message_read(m, "v", "u", &a->rsn);
		else if (!strcmp(k, "Frequency"))
			r = sd_bus_message_read(m, "v", "u", &a->freq);
		else if (!strcmp(k, "Strength"))
			r = sd_bus_message_read(m, "v", "y", &a->strength);
		else if (!strcmp(k, "HwAddress")) {
			if ((r = sd_bus_message_read(m, "v", "s", &s)) >= 0)
				snprintf(a->bssid, sizeof(a->bssid), "%s", s);
		} else
			r = sd_bus_message_skip(m, "v");
		if (r >= 0)
			r = sd_bus_message_exit_container(m);
	}
	sd_bus_message_unref(m);
	return r < 0 || a->ssid_len < 0 ? -1 : 0;
}

/* What the last scan saw: the number of them, -1 if it cannot be read */
static int read_aps(struct ap *a, int max)
{
	sd_bus_message *m = NULL;
	const char *o;
	int n = 0;

	if (sd_bus_get_property(g.bus, NM, g.dev, NM_WIRELESS, "AccessPoints", NULL, &m, "ao") < 0)
		return -1;
	if (sd_bus_message_enter_container(m, 'a', "o") > 0)
		while (n < max && sd_bus_message_read(m, "o", &o) > 0)
			if (read_ap(o, &a[n]) == 0)
				n++;
	sd_bus_message_unref(m);
	return n;
}

/* One saved connection's settings: 0 if it is a Wi-Fi network */
static int read_saved(const char *path, struct saved *s)
{
	sd_bus_message *m = NULL;
	const char *set, *k, *a, *b;
	int wifi = 0, r;

	memset(s, 0, sizeof(*s));
	snprintf(s->path, sizeof(s->path), "%s", path);
	if (sd_bus_call_method(g.bus, NM, path, NM_CONNECTION, "GetSettings", NULL, &m, NULL) < 0)
		return -1;
	r = sd_bus_message_enter_container(m, 'a', "{sa{sv}}");
	while (r >= 0 && (r = sd_bus_message_enter_container(m, 'e', "sa{sv}")) > 0) {
		if ((r = sd_bus_message_read(m, "s", &set)) < 0 || (r = sd_bus_message_enter_container(m, 'a', "{sv}")) < 0)
			break;
		while ((r = sd_bus_message_enter_container(m, 'e', "sv")) > 0) {
			if ((r = sd_bus_message_read(m, "s", &k)) < 0)
				break;
			if (!strcmp(set, "802-11-wireless") && !strcmp(k, "ssid")) {
				if ((r = sd_bus_message_enter_container(m, 'v', "ay")) < 0)
					break;
				s->ssid_len = read_ssid(m, s->ssid);
				wifi = s->ssid_len > 0;
				r = sd_bus_message_exit_container(m);
			} else if (!strcmp(set, "user") && !strcmp(k, "data")) {
				if ((r = sd_bus_message_enter_container(m, 'v', "a{ss}")) < 0 ||
				    (r = sd_bus_message_enter_container(m, 'a', "{ss}")) < 0)
					break;
				while ((r = sd_bus_message_read(m, "{ss}", &a, &b)) > 0)
					if (!strcmp(a, MARK_KEY))
						s->imported = 1;
				if (r >= 0 && (r = sd_bus_message_exit_container(m)) >= 0)
					r = sd_bus_message_exit_container(m);
			} else
				r = sd_bus_message_skip(m, "v");
			if (r < 0 || (r = sd_bus_message_exit_container(m)) < 0)
				break;
		}
		if (r < 0 || (r = sd_bus_message_exit_container(m)) < 0)
			break;
		r = sd_bus_message_exit_container(m);
	}
	sd_bus_message_unref(m);
	return r < 0 || !wifi ? -1 : 0;
}

static int read_all_saved(struct saved *s, int max)
{
	sd_bus_message *m = NULL;
	const char *o;
	int n = 0;

	if (sd_bus_call_method(g.bus, NM, NM_SETTINGS_PATH, NM_SETTINGS, "ListConnections", NULL, &m, NULL) < 0)
		return -1;
	if (sd_bus_message_enter_container(m, 'a', "o") > 0)
		while (n < max && sd_bus_message_read(m, "o", &o) > 0)
			if (read_saved(o, &s[n]) == 0)
				n++;
	sd_bus_message_unref(m);
	return n;
}

static int is_named(const struct saved *s, const unsigned char *ssid, int n)
{
	return s->ssid_len == n && !memcmp(s->ssid, ssid, (size_t)n);
}

static int delete_saved(const char *path)
{
	return sd_bus_call_method(g.bus, NM, path, NM_CONNECTION, "Delete", NULL, NULL, NULL);
}

/* The number at the end of a connection's object path, which the menus use as its ID */
static int path_id(const char *path)
{
	const char *s = strrchr(path, '/');
	return s && s[1] ? atoi(s + 1) : -1;
}

/* The saved connection in use, "/" if none */
static void current(char *out, size_t n)
{
	char act[128];
	prop_o(g.dev, NM_DEVICE, "ActiveConnection", act, sizeof(act));
	snprintf(out, n, "/");
	if (strcmp(act, "/"))
		prop_o(act, NM_ACTIVE, "Connection", out, n);
}

/* The first address of the device's IP configuration in config (Ip4Config or Ip6Config) that is not link-local */
static int address(const char *config, const char *iface, char *out, size_t n, uint32_t *bits)
{
	char p[128];
	sd_bus_message *m = NULL;
	const char *k, *a;
	int found = 0, r;

	prop_o(g.dev, NM_DEVICE, config, p, sizeof(p));
	if (!strcmp(p, "/") || sd_bus_get_property(g.bus, NM, p, iface, "AddressData", NULL, &m, "aa{sv}") < 0)
		return -1;
	r = sd_bus_message_enter_container(m, 'a', "a{sv}");
	while (r >= 0 && !found && (r = sd_bus_message_enter_container(m, 'a', "{sv}")) > 0) {
		char addr[64] = "";
		uint32_t b = 0;
		while ((r = sd_bus_message_enter_container(m, 'e', "sv")) > 0) {
			if ((r = sd_bus_message_read(m, "s", &k)) < 0)
				break;
			if (!strcmp(k, "address")) {
				if ((r = sd_bus_message_read(m, "v", "s", &a)) >= 0)
					snprintf(addr, sizeof(addr), "%s", a);
			} else if (!strcmp(k, "prefix"))
				r = sd_bus_message_read(m, "v", "u", &b);
			else
				r = sd_bus_message_skip(m, "v");
			if (r < 0 || (r = sd_bus_message_exit_container(m)) < 0)
				break;
		}
		if (r < 0 || (r = sd_bus_message_exit_container(m)) < 0)
			break;
		if (addr[0] && strncasecmp(addr, "fe80:", 5)) {
			snprintf(out, n, "%s", addr);
			*bits = b;
			found = 1;
		}
	}
	sd_bus_message_unref(m);
	return found ? 0 : -1;
}

/* The device's IPv4 address, once the kernel has it too: NetworkManager names it a moment earlier, while it still asks
 * the network whether somebody else has it, and SSH cannot listen on it before. */
static int address4(char *out, size_t n, uint32_t *bits)
{
	struct sockaddr_in a = { .sin_family = AF_INET };
	int s, r = -1;
	if (address("Ip4Config", NM_IP4, out, n, bits) < 0 || inet_pton(AF_INET, out, &a.sin_addr) != 1)
		return -1;
	s = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
	if (s >= 0) {
		r = bind(s, (struct sockaddr *)&a, sizeof(a));
		close(s);
	}
	return r;
}

/* --- what a new network is ---------------------------------------------------------------------------------- */

struct net {
	unsigned char ssid[32];
	int ssid_len;
	const char *key_mgmt;     /* NULL: open */
	char pass[128];           /* a password, or a derived key of 64 hex digits */
	const char *eap;          /* peap or ttls, NULL: not enterprise */
	char user[256];
	const char *server;
	int hidden;               /* asked for by name: no scan saw it */
	int imported;
};

static int open_setting(sd_bus_message *m, const char *name)
{
	int r = sd_bus_message_open_container(m, 'e', "sa{sv}");
	if (r >= 0)
		r = sd_bus_message_append(m, "s", name);
	return r < 0 ? r : sd_bus_message_open_container(m, 'a', "{sv}");
}

static int close_setting(sd_bus_message *m)
{
	int r = sd_bus_message_close_container(m);
	return r < 0 ? r : sd_bus_message_close_container(m);
}

/* The settings of w as NetworkManager takes them (a{sa{sv}}). Its name there is not the network's: that would put the
 * network's name into every log line about it. */
static int append_settings(sd_bus_message *m, const struct net *w)
{
	int r;
#define DO(x) do { if ((r = (x)) < 0) return r; } while (0)
	DO(sd_bus_message_open_container(m, 'a', "{sa{sv}}"));
	DO(open_setting(m, "connection"));
	DO(sd_bus_message_append(m, "{sv}{sv}{sv}", "type", "s", "802-11-wireless", "id", "s",
				 w->imported ? "from Android" : "from Linux", "interface-name", "s", IFACE));
	/* A network of the user's own choice in Linux first, when both are in reach. */
	if (w->imported)
		DO(sd_bus_message_append(m, "{sv}", "autoconnect-priority", "i", -1));
	DO(close_setting(m));
	DO(open_setting(m, "802-11-wireless"));
	DO(sd_bus_message_open_container(m, 'e', "sv"));
	DO(sd_bus_message_append(m, "s", "ssid"));
	DO(sd_bus_message_open_container(m, 'v', "ay"));
	DO(sd_bus_message_append_array(m, 'y', w->ssid, (size_t)w->ssid_len));
	DO(sd_bus_message_close_container(m));
	DO(sd_bus_message_close_container(m));
	if (w->hidden)
		DO(sd_bus_message_append(m, "{sv}", "hidden", "b", 1));
	DO(close_setting(m));
	if (w->key_mgmt) {
		DO(open_setting(m, "802-11-wireless-security"));
		DO(sd_bus_message_append(m, "{sv}", "key-mgmt", "s", w->key_mgmt));
		if (!w->eap && w->pass[0])
			DO(sd_bus_message_append(m, "{sv}", "psk", "s", w->pass));
		DO(close_setting(m));
	}
	if (w->eap) {
		DO(open_setting(m, "802-1x"));
		DO(sd_bus_message_append(m, "{sv}{sv}{sv}{sv}{sv}{sv}", "eap", "as", 1, w->eap, "identity", "s", w->user,
					 "password", "s", w->pass, "phase2-auth", "s", !strcmp(w->eap, "ttls") ? "pap" : "mschapv2",
					 "system-ca-certs", "b", 1, "domain-suffix-match", "s", w->server));
		DO(close_setting(m));
	}
	if (w->imported) {
		DO(open_setting(m, "user"));
		DO(sd_bus_message_append(m, "{sv}", "data", "a{ss}", 1, MARK_KEY, "yes"));
		DO(close_setting(m));
	}
	return sd_bus_message_close_container(m);
#undef DO
}

/* --- verbs -------------------------------------------------------------------------------------------------- */

static int v_status(void)
{
	char ap[128], ssid[140], ip[64];
	uint32_t state = 0, bits;
	struct ap a;

	if (nm_open() < 0 || prop_u(g.dev, NM_DEVICE, "State", &state) < 0) {
		printf("wifi none\nok\n");
		return 0;
	}
	printf("wifi wpa_state=%s\n", state >= ST_IP_CONFIG && state <= ST_ACTIVATED ? "COMPLETED" :
	       state >= ST_PREPARE && state < ST_IP_CONFIG ? "connecting" : state <= ST_UNAVAILABLE ? "not ready" : "not connected");
	prop_o(g.dev, NM_WIRELESS, "ActiveAccessPoint", ap, sizeof(ap));
	if (state >= ST_IP_CONFIG && state <= ST_ACTIVATED && strcmp(ap, "/") && read_ap(ap, &a) == 0) {
		uint32_t k = a.wpa | a.rsn;
		escaped(a.ssid, a.ssid_len, ssid);
		printf("wifi ssid=%s\nwifi key_mgmt=%s\nwifi freq=%u\n", ssid, k & KEY_SAE ? k & KEY_PSK ? "WPA2/WPA3" : "WPA3" :
		       k & KEY_PSK ? "WPA2" : k & (KEY_8021X | KEY_SUITE_B) ? "enterprise" : k & KEY_OWE ? "OWE" : "NONE", a.freq);
		if (address("Ip4Config", NM_IP4, ip, sizeof(ip), &bits) == 0)
			printf("wifi ip_address=%s\n", ip);
		if (address("Ip6Config", NM_IP6, ip, sizeof(ip), &bits) == 0)
			printf("wifi ip6_address=%s\n", ip);
	}
	printf("ok\n");
	return 0;
}

static int v_list(void)
{
	static struct ap a[NETS_MAX];
	char hex[70], fl[120];
	int n = read_aps(a, NETS_MAX), i;
	if (n < 0)
		return err("the networks cannot be read");
	for (i = 0; i < n; i++) {
		tohex(a[i].ssid, a[i].ssid_len, hex);
		flags_text(&a[i], fl, sizeof(fl));
		printf("net %s %u %d %s %s\n", a[i].bssid[0] ? a[i].bssid : "-", a[i].freq, dbm(a[i].strength), fl, hex[0] ? hex : "-");
	}
	printf("ok\n");
	return 0;
}

static int v_saved(void)
{
	static struct saved s[SAVED_MAX];
	char now[128], hex[70];
	int n = read_all_saved(s, SAVED_MAX), i;
	if (n < 0)
		return err("the saved networks cannot be read");
	current(now, sizeof(now));
	for (i = 0; i < n; i++) {
		tohex(s[i].ssid, s[i].ssid_len, hex);
		printf("saved %d %s %s\n", path_id(s[i].path), hex, strcmp(now, s[i].path) ? "-" : "[CURRENT]");
	}
	printf("ok\n");
	return 0;
}

static int v_scan(void)
{
	sd_bus_error e = SD_BUS_ERROR_NULL;
	int r = sd_bus_call_method(g.bus, NM, g.dev, NM_WIRELESS, "RequestScan", &e, NULL, "a{sv}", 0);
	/* refused while one runs or has just run: its networks are as good */
	if (r < 0 && !sd_bus_error_has_name(&e, NM_DEVICE ".NotAllowed"))
		return err("the scan was refused");
	printf("ok\n");
	return 0;
}

static int v_forget(const char *word)
{
	static struct saved s[SAVED_MAX];
	int n, i, id;
	if (!word[0] || strspn(word, "0123456789") != strlen(word) || strlen(word) > 9)
		return err("usage: forget ID");
	id = atoi(word);
	n = read_all_saved(s, SAVED_MAX);
	for (i = 0; i < n; i++)
		if (path_id(s[i].path) == id) {
			if (delete_saved(s[i].path) < 0)
				return err("NetworkManager did not delete it");
			printf("ok\n");
			return 0;
		}
	return err("no such saved network");
}

static int on_state(sd_bus_message *m, void *data, sd_bus_error *e)
{
	uint32_t now, old, why;
	(void)data;
	(void)e;
	if (sd_bus_message_read(m, "uuu", &now, &old, &why) >= 0 && now == ST_FAILED && !g.failed) {
		g.failed = 1;
		g.reason = why;
	}
	return 0;
}

/* Why a join failed, in words for the menu (NMDeviceStateReason) */
static const char *why_failed(uint32_t r, int need)
{
	/* A network that was seen and does not answer has refused: with WPA3 a wrong password looks like that. */
	if (r == 53 && g.seen)
		r = 8;
	switch (r) {
	case 5: case 6: case 15: case 16: case 17:
		return "the network gave no address";
	case 7: case 8: case 9: case 10: case 11:
		return need & NEED_USER ? "refused: are the user name, the password and the server's name right?" :
		       need & NEED_PASSWORD ? "refused: is the password right?" : "the network refused the connection";
	case 53:
		return "no network of that name in reach";
	default:
		return "the connection failed";
	}
}

/* The address and prefix length of the DHCP server's answer. NetworkManager has them here also when it does not set
 * the address, which it never does for one on the USB link's subnet (its patch in this image). */
static int leased(char *out, size_t n, uint32_t *bits)
{
	sd_bus_message *m = NULL;
	char cfg[128];
	struct in_addr a;
	int got = 0;

	prop_o(g.dev, NM_DEVICE, "Dhcp4Config", cfg, sizeof(cfg));
	if (!strcmp(cfg, "/") || sd_bus_get_property(g.bus, NM, cfg, NM_DHCP4, "Options", NULL, &m, "a{sv}") < 0)
		return -1;
	if (sd_bus_message_enter_container(m, 'a', "{sv}") > 0)
		while (sd_bus_message_enter_container(m, 'e', "sv") > 0) {
			const char *k, *v;
			if (sd_bus_message_read(m, "s", &k) < 0)
				break;
			if (strcmp(k, "ip_address") && strcmp(k, "subnet_mask")) {
				if (sd_bus_message_skip(m, "v") < 0)
					break;
			} else {
				if (sd_bus_message_read(m, "v", "s", &v) < 0 || inet_pton(AF_INET, v, &a) != 1)
					break;
				if (!strcmp(k, "ip_address")) {
					snprintf(out, n, "%s", v);
					got |= 1;
				} else {
					*bits = (uint32_t)__builtin_popcount(a.s_addr);
					got |= 2;
				}
			}
			sd_bus_message_exit_container(m);
		}
	sd_bus_message_unref(m);
	if (!(got & 2))
		*bits = 32;
	return got & 1 ? 0 : -1;
}

/* 1: the network in use has an address (ip, bits) that overlaps the USB link's */
static int over_usb(char *ip, size_t n, uint32_t *bits)
{
	struct in_addr a;
	return (leased(ip, n, bits) == 0 || address("Ip4Config", NM_IP4, ip, n, bits) == 0) &&
	       inet_pton(AF_INET, ip, &a) == 1 && overlaps_usb(ntohl(a.s_addr), *bits);
}

static void leave(void)
{
	char act[128];
	prop_o(g.dev, NM_DEVICE, "ActiveConnection", act, sizeof(act));
	if (strcmp(act, "/"))
		sd_bus_call_method(g.bus, NM, NM_PATH, NM, "DeactivateConnection", NULL, NULL, "o", act);
}

/* Waits for the activation at path. 0: in use, with an IPv4 address if the network gives one (streaming and SSH need
 * it; NetworkManager is content with an IPv6 one, which comes first); else the answer is given. need: what the network
 * asks for (NEED_*). right: called once the password is known to be right. */
static int wait_active(const char *active, int need, void (*right)(const char *con), const char *con)
{
	struct timespec t0, t;
	char ip[64];
	uint32_t bits;
	int told = 0;
	time_t up = 0, ended = 0;

	clock_gettime(CLOCK_MONOTONIC, &t0);
	for (;;) {
		uint32_t as = 0, ds = 0;
		char cur[128];
		int r;
		while ((r = sd_bus_process(g.bus, NULL)) > 0)
			;
		if (r < 0)
			return err("NetworkManager ended");
		if (g.failed)
			return err(why_failed(g.reason, need));
		clock_gettime(CLOCK_MONOTONIC, &t);
		/* The reason comes with the device's signal, shortly after the connection's own end. */
		if (prop_u(active, NM_ACTIVE, "State", &as) < 0 || as >= 3) {
			if (!ended)
				ended = t.tv_sec;
			if (t.tv_sec - ended >= 2)
				return err("the connection ended");
			sd_bus_wait(g.bus, 300000);
			continue;
		}
		prop_o(g.dev, NM_DEVICE, "ActiveConnection", cur, sizeof(cur));
		prop_u(g.dev, NM_DEVICE, "State", &ds);
		if (as == 2 && !up)
			up = t.tv_sec;
		if (!strcmp(cur, active) && over_usb(ip, sizeof(ip), &bits)) {
			leave();
			return err("left: its addresses include the USB cable's (10.42.0.x); change the range on the router");
		}
		if (!told && !strcmp(cur, active) && ds >= ST_IP_CONFIG && ds <= ST_ACTIVATED &&
		    (address4(ip, sizeof(ip), &bits) == 0 || (up && t.tv_sec - up >= IPV4_S))) {
			told = 1;
			if (right)
				right(con);
		}
		if (up && told)
			return 0;
		if (t.tv_sec - t0.tv_sec >= JOIN_S)
			return err(ds >= ST_IP_CONFIG && ds <= ST_ACTIVATED ? "joined, but the network gave no address" :
				   "no answer from the network");
		sd_bus_wait(g.bus, 300000);
	}
}

/* The new network has taken the password: kept from now on (it was in memory only). */
static void keep(const char *con)
{
	sd_bus_message *m = NULL;
	if (sd_bus_message_new_method_call(g.bus, &m, NM, con, NM_CONNECTION, "Update2") >= 0 &&
	    sd_bus_message_append(m, "a{sa{sv}}ua{sv}", 0, 0x1u /* TO_DISK */, 0) >= 0)
		sd_bus_call(g.bus, m, 0, NULL, NULL);
	sd_bus_message_unref(m);
}

static int activate(const char *con, int need)
{
	sd_bus_message *m = NULL;
	const char *o = NULL;
	char act[128];
	int rc;
	if (sd_bus_call_method(g.bus, NM, NM_PATH, NM, "ActivateConnection", NULL, &m, "ooo", con, g.dev, "/") < 0 ||
	    sd_bus_message_read(m, "o", &o) <= 0) {
		sd_bus_message_unref(m);
		return err("NetworkManager refused the network");
	}
	snprintf(act, sizeof(act), "%s", o);
	sd_bus_message_unref(m);
	rc = wait_active(act, need, NULL, con);
	if (!rc)
		printf("ok\n");
	return rc;
}

static int join_new(const struct net *w, const struct saved *s, int n)
{
	sd_bus_message *q = NULL, *m = NULL;
	const char *con = NULL, *act = NULL;
	char c[128], a[128];
	int r, i;

	r = sd_bus_message_new_method_call(g.bus, &q, NM, NM_PATH, NM, "AddAndActivateConnection2");
	if (r >= 0)
		r = sd_bus_message_sensitive(q);
	if (r >= 0)
		r = append_settings(q, w);
	/* In memory only, and gone with its first disconnection, until keep(). */
	if (r >= 0)
		r = sd_bus_message_append(q, "ooa{sv}", g.dev, "/", 1, "persist", "s", "volatile");
	if (r >= 0)
		r = sd_bus_call(g.bus, q, 0, NULL, &m);
	sd_bus_message_unref(q);
	if (r < 0 || sd_bus_message_read(m, "oo", &con, &act) <= 0) {
		sd_bus_message_unref(m);
		return err("NetworkManager refused the network");
	}
	snprintf(c, sizeof(c), "%s", con);
	snprintf(a, sizeof(a), "%s", act);
	sd_bus_message_unref(m);
	r = wait_active(a, w->eap ? NEED_USER : w->pass[0] ? NEED_PASSWORD : 0, keep, c);
	if (r)
		return r;
	/* It replaces what was saved under that name. */
	for (i = 0; i < n; i++)
		if (is_named(&s[i], w->ssid, w->ssid_len) && strcmp(s[i].path, c))
			delete_saved(s[i].path);
	printf("ok\n");
	return 0;
}

/* One request (the words of its line) */
static int join(char **f, int nf)
{
	static struct saved s[SAVED_MAX];
	static struct ap a[NETS_MAX];
	struct net w = { 0 };
	uint32_t keys = 0;
	int need = 0, seen = 0, n, na, i, rc = -1;

	w.ssid_len = nf >= 1 ? unhex(f[0], w.ssid, 1, 32) : -1;
	if (w.ssid_len < 0)
		return err("a network name has 1 to 32 bytes, in hex");
	if (nf == 5 && (!strcmp(f[1], "peap") || !strcmp(f[1], "ttls"))) {
		w.eap = f[1];
		w.server = f[4];
		if (text_from_hex(f[2], w.user, 1, 200) < 0 || text_from_hex(f[3], w.pass, 1, 120) < 0)
			rc = err("the user name and the password have printable characters only");
		else if (!is_server(w.server))
			rc = err("the server's name is missing: ask who runs the network");
	} else if (nf == 2) {
		if (text_from_hex(f[1], w.pass, 8, 63) < 0)
			rc = err("a password has 8 to 63 printable characters");
	} else if (nf != 1)
		rc = err("usage: SSIDHEX [PASSHEX | peap|ttls USERHEX PASSHEX SERVER]");
	if (rc >= 0)
		goto out;

	n = read_all_saved(s, SAVED_MAX);
	na = read_aps(a, NETS_MAX);
	for (i = 0; i < na; i++)
		if (a[i].ssid_len == w.ssid_len && !memcmp(a[i].ssid, w.ssid, (size_t)w.ssid_len)) {
			need |= needs(&a[i]);
			keys |= a[i].rsn | a[i].wpa;
			seen = g.seen = 1;
		}
	if (nf == 1) {
		for (i = 0; i < n; i++)
			if (is_named(&s[i], w.ssid, w.ssid_len)) {
				rc = activate(s[i].path, need ? need : NEED_PASSWORD);
				goto out;
			}
		if (seen && !(need & NEED_NOTHING)) {
			rc = err(need & NEED_PASSWORD ? "this network needs a password" : need & NEED_USER ?
				 "an enterprise network: it needs a user name, a password and its server's name" :
				 "WEP is not supported: it protects nothing");
			goto out;
		}
		if (seen && !(keys & KEY_OWE_TM) && (keys & KEY_OWE))
			w.key_mgmt = "owe";
	} else if (w.eap) {
		if (seen && !(need & NEED_USER)) {
			rc = err("not an enterprise network");
			goto out;
		}
		w.key_mgmt = "wpa-eap";
	} else {
		if (seen && !(need & NEED_PASSWORD)) {
			rc = err(need & NEED_USER ? "an enterprise network: it needs a user name and its server's name too" :
				 need & NEED_WEP ? "WEP is not supported: it protects nothing" : "this network has no password");
			goto out;
		}
		/* WPA3 alone; else WPA2, with which NetworkManager also offers WPA3 where the network has both */
		w.key_mgmt = seen && (keys & KEY_SAE) && !(keys & KEY_PSK) ? "sae" : "wpa-psk";
	}
	w.hidden = !seen;
	rc = join_new(&w, s, n < 0 ? 0 : n);
out:
	explicit_bzero(&w, sizeof(w));
	return rc;
}

/* One line of standard input into b, without its end; -1 if there is none or it is longer */
static int read_request(char *b, size_t n)
{
	size_t got = 0;
	ssize_t r;
	while (got < n && (r = read(0, b + got, n - got)) != 0) {
		if (r < 0) {
			if (errno == EINTR)
				continue;
			return -1;
		}
		got += (size_t)r;
		if (memchr(b, '\n', got))
			break;
	}
	if (got == n)
		return -1;
	b[got] = 0;
	b[strcspn(b, "\n")] = 0;
	return b[0] ? 0 : -1;
}

/* Until the radio can join: right after NetworkManager's start, and after the headset's sleep, it takes a moment. */
static int wait_ready(void)
{
	struct timespec p = { 0, 200000000 };
	uint32_t st = 0;
	int i;
	for (i = 0; i < READY_S * 5; i++) {
		if (prop_u(g.dev, NM_DEVICE, "State", &st) >= 0 && st > ST_UNAVAILABLE)
			return 0;
		nanosleep(&p, NULL);
	}
	return -1;
}

static int v_connect(void)
{
	char b[1024], *f[6];
	int nf = 0, rc;
	if (read_request(b, sizeof(b)) < 0) {
		explicit_bzero(b, sizeof(b));
		return err("no request on standard input");
	}
	for (char *p = b; p && nf < 6; nf++) {
		f[nf] = p;
		p = strchr(p, ' ');
		if (p)
			*p++ = 0;
	}
	if (wait_ready() < 0)
		rc = err("the Wi-Fi radio is not ready");
	else if (sd_bus_match_signal(g.bus, NULL, NM, g.dev, NM_DEVICE, "StateChanged", on_state, NULL) < 0)
		rc = err("NetworkManager cannot be watched");
	else
		rc = join(f, nf);
	explicit_bzero(b, sizeof(b));
	return rc;
}

/* The name of a network as a wpa_supplicant file gives it: in hex, or as plain text between quotes. */
static int file_ssid(const char *v, unsigned char *out)
{
	size_t l = strlen(v);
	if (v[0] != '"')
		return unhex(v, out, 1, 32);
	if (l < 3 || l > 34 || v[l - 1] != '"')
		return -1;
	memcpy(out, v + 1, l - 2);
	return (int)(l - 2);
}

/* The app's file (WifiCredential.java) or the user's own: one network block with the name and the derived key. */
static int read_import(FILE *f, struct net *w)
{
	char l[200], *v;
	int psk = 0;
	while (fgets(l, sizeof(l), f)) {
		l[strcspn(l, "\r\n")] = 0;
		v = l + strspn(l, " \t");
		if (!strncmp(v, "ssid=", 5))
			w->ssid_len = file_ssid(v + 5, w->ssid);
		else if (!strncmp(v, "psk=", 4) && strlen(v + 4) == 64 && strspn(v + 4, "0123456789abcdefABCDEF") == 64) {
			memcpy(w->pass, v + 4, 65);
			psk = 1;
		}
	}
	explicit_bzero(l, sizeof(l));
	return w->ssid_len > 0 && psk ? 0 : -1;
}

/* Is key the one NetworkManager has for the network at path? */
static int same_key(const char *path, const char *key)
{
	sd_bus_message *m = NULL;
	const char *set, *k, *v;
	int same = 0, r;
	if (sd_bus_call_method(g.bus, NM, path, NM_CONNECTION, "GetSecrets", NULL, &m, "s", "802-11-wireless-security") < 0)
		return 0;
	sd_bus_message_sensitive(m);
	r = sd_bus_message_enter_container(m, 'a', "{sa{sv}}");
	while (r >= 0 && (r = sd_bus_message_enter_container(m, 'e', "sa{sv}")) > 0) {
		if ((r = sd_bus_message_read(m, "s", &set)) < 0 || (r = sd_bus_message_enter_container(m, 'a', "{sv}")) < 0)
			break;
		while ((r = sd_bus_message_enter_container(m, 'e', "sv")) > 0) {
			if ((r = sd_bus_message_read(m, "s", &k)) < 0)
				break;
			if (!strcmp(k, "psk")) {
				if ((r = sd_bus_message_read(m, "v", "s", &v)) >= 0)
					same = !strcasecmp(v, key);
			} else
				r = sd_bus_message_skip(m, "v");
			if (r < 0 || (r = sd_bus_message_exit_container(m)) < 0)
				break;
		}
		if (r < 0 || (r = sd_bus_message_exit_container(m)) < 0)
			break;
		r = sd_bus_message_exit_container(m);
	}
	sd_bus_message_unref(m);
	return same;
}

static int v_import(const char *file)
{
	static struct saved s[SAVED_MAX];
	/* Asked for by its name: a network that does not show it was joined so before, too. */
	struct net w = { .key_mgmt = "wpa-psk", .hidden = 1, .imported = 1 };
	sd_bus_message *q = NULL;
	const char *old = NULL, *done = "ok added";
	FILE *f = fopen(file, "re");
	int n, i, r;

	r = f ? read_import(f, &w) : -1;
	if (f)
		fclose(f);
	if (r < 0) {
		explicit_bzero(&w, sizeof(w));
		return err("not the app's Wi-Fi file");
	}
	n = read_all_saved(s, SAVED_MAX);
	if (n < 0) {
		explicit_bzero(&w, sizeof(w));
		return err("the saved networks cannot be read");
	}
	for (i = 0; i < n; i++)
		if (is_named(&s[i], w.ssid, w.ssid_len)) {
			if (!s[i].imported) {
				explicit_bzero(&w, sizeof(w));
				printf("ok kept: saved in Linux under that name\n");
				return 0;
			}
			old = s[i].path;
		}
	if (old && same_key(old, w.pass)) {
		explicit_bzero(&w, sizeof(w));
		printf("ok kept\n");
		return 0;
	}
	if (old) {
		r = sd_bus_message_new_method_call(g.bus, &q, NM, old, NM_CONNECTION, "Update2");
		done = "ok its key brought up to date";
	} else
		r = sd_bus_message_new_method_call(g.bus, &q, NM, NM_SETTINGS_PATH, NM_SETTINGS, "AddConnection2");
	if (r >= 0)
		r = sd_bus_message_sensitive(q);
	if (r >= 0)
		r = append_settings(q, &w);
	if (r >= 0)
		r = sd_bus_message_append(q, "ua{sv}", 0x1u /* TO_DISK */, 0);
	if (r >= 0)
		r = sd_bus_call(g.bus, q, 0, NULL, NULL);
	sd_bus_message_unref(q);
	explicit_bzero(&w, sizeof(w));
	if (r < 0)
		return err("NetworkManager refused the network");
	printf("%s\n", done);
	return 0;
}

static int v_lease(void)
{
	char ip[64], cfg[128], gw[64] = "";
	uint32_t bits = 0, state = 0;
	struct in_addr a;
	char *s = NULL;

	if (prop_u(g.dev, NM_DEVICE, "State", &state) >= 0 && state >= ST_IP_CONFIG && state < ST_DEACTIVATING &&
	    over_usb(ip, sizeof(ip), &bits)) {
		leave();
		printf("lease refused %s/%u\n", ip, bits);
		return 0;
	}
	if (state < ST_IP_CONFIG || state >= ST_DEACTIVATING ||
	    address4(ip, sizeof(ip), &bits) < 0 || inet_pton(AF_INET, ip, &a) != 1) {
		printf("lease none\n");
		return 0;
	}
	prop_o(g.dev, NM_DEVICE, "Ip4Config", cfg, sizeof(cfg));
	if (sd_bus_get_property_string(g.bus, NM, cfg, NM_IP4, "Gateway", NULL, &s) >= 0)
		snprintf(gw, sizeof(gw), "%s", s);
	free(s);
	printf("lease %s/%u %s\n", ip, bits, gw[0] ? gw : "none");
	return 0;
}

static int selftest(void)
{
	int bad = 0;
	char t[200];
	unsigned char b[32];
	struct ap a = { .rsn = KEY_PSK | KEY_SAE };
	struct net w = { 0 };
#define T(x) do { if (!(x)) { fprintf(stderr, "selftest: %s\n", #x); bad = 1; } } while (0)
	T(unhex("4a6F", b, 1, 32) == 2 && b[0] == 0x4a && b[1] == 0x6f);
	T(unhex("", b, 1, 32) < 0 && unhex("4", b, 1, 32) < 0 && unhex("zz", b, 1, 32) < 0 && unhex("414243", b, 1, 2) < 0);
	T(text_from_hex("3132333435363738", t, 8, 63) == 8 && !strcmp(t, "12345678"));
	T(text_from_hex("31323334353637", t, 8, 63) < 0 && text_from_hex("31323334353637380a", t, 8, 63) < 0 && !t[0]);
	escaped((const unsigned char *)"a\\\xc3\n", 4, t);
	T(!strcmp(t, "a\\\\\\xc3\\x0a"));
	T(is_server("radius.example.org") && is_server("example.org") && !is_server("org") && !is_server("a b.c") &&
	  !is_server(".org") && !is_server("x.") && !is_server("any"));
	T(overlaps_usb(0x0a2a0005, 24) && overlaps_usb(0x0a000001, 8) && overlaps_usb(0x0a2a0005, 32));
	T(!overlaps_usb(0x0a2a0105, 24) && !overlaps_usb(0xc0a80105, 16));
	T(needs(&a) == NEED_PASSWORD);
	a = (struct ap){ .rsn = KEY_8021X };
	T(needs(&a) == NEED_USER);
	a = (struct ap){ .flags = AP_PRIVACY };
	T(needs(&a) == NEED_WEP);
	a = (struct ap){ .rsn = KEY_OWE };
	T(needs(&a) == NEED_NOTHING);
	T(dbm(100) == -40 && dbm(0) == -100);
	T(path_id(NM_PATH "/Settings/12") == 12);
	{
		char c[] = "network={\n\tssid=4e6574\n\tscan_ssid=1\n\tkey_mgmt=WPA-PSK\n\tieee80211w=1\n\tpsk="
			   "00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff\n}\n";
		FILE *f = fmemopen(c, strlen(c), "r");
		T(f && read_import(f, &w) == 0 && w.ssid_len == 3 && !memcmp(w.ssid, "Net", 3) && strlen(w.pass) == 64);
		if (f)
			fclose(f);
		memset(&w, 0, sizeof(w));
		f = fmemopen(c, 20, "r");
		T(f && read_import(f, &w) < 0);
		if (f)
			fclose(f);
	}
#undef T
	puts(bad ? "selftest FAILED" : "selftest ok");
	return bad;
}

int main(int argc, char **argv)
{
	const char *v = argc > 1 ? argv[1] : "";

	if (!strcmp(v, "--selftest"))
		return selftest();
	setvbuf(stdout, NULL, _IOLBF, 0);
	signal(SIGALRM, on_alarm);
	alarm(ALL_S);
	if (!strcmp(v, "status") && argc == 2)
		return v_status();
	if (!((!strcmp(v, "list") || !strcmp(v, "saved") || !strcmp(v, "scan") || !strcmp(v, "connect") || !strcmp(v, "lease")) &&
	      argc == 2) && !((!strcmp(v, "forget") || !strcmp(v, "import")) && argc == 3))
		return err("usage: oqvr-wifi status | list | saved | scan | connect | forget ID | import FILE | lease");
	if (nm_open() < 0)
		return err("NetworkManager does not run, or has no wlan0");
	if (!strcmp(v, "list"))
		return v_list();
	if (!strcmp(v, "saved"))
		return v_saved();
	if (!strcmp(v, "scan"))
		return v_scan();
	if (!strcmp(v, "connect"))
		return v_connect();
	if (!strcmp(v, "forget"))
		return v_forget(argv[2]);
	if (!strcmp(v, "import"))
		return v_import(argv[2]);
	return v_lease();
}
