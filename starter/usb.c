// SPDX-License-Identifier: GPL-3.0-or-later
// The USB link: the network adapter Linux on the headset has too (../initramfs/init.sh), with the same names and addresses,
// so that a PC set up for one works with the other.
#include "starter.h"
#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <net/if.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#define G "/config/usb_gadget/oqvr"

static bool address(const char *ifname)
{
	struct ifreq r = { 0 };
	struct sockaddr_in *a = (struct sockaddr_in *)&r.ifr_addr;
	int s = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
	bool ok;

	snprintf(r.ifr_name, IFNAMSIZ, "%s", ifname);
	a->sin_family = AF_INET;
	inet_pton(AF_INET, USB_SELF, &a->sin_addr);
	ok = s >= 0 && !ioctl(s, SIOCSIFADDR, &r);
	inet_pton(AF_INET, "255.255.255.0", &a->sin_addr);
	ok = ok && !ioctl(s, SIOCSIFNETMASK, &r) && !ioctl(s, SIOCGIFFLAGS, &r);
	r.ifr_flags |= IFF_UP;
	ok = ok && !ioctl(s, SIOCSIFFLAGS, &r);
	if (s >= 0)
		close(s);
	return ok;
}

const char *usb_up(void)
{
	static const char *const dirs[] = { "", "/strings/0x409", "/configs/c.1", "/configs/c.1/strings/0x409",
					    "/functions/ecm.usb0" };
	static const char *const vals[][2] = {
		{ "/idVendor", "0x1d6b" }, { "/idProduct", "0x0105" },
		{ "/strings/0x409/serialnumber", "OQVR" }, { "/strings/0x409/manufacturer", "OQVR" },
		{ "/strings/0x409/product", "Starter" }, { "/configs/c.1/strings/0x409/configuration", "ECM" },
		{ "/configs/c.1/MaxPower", "250" }, { "/functions/ecm.usb0/dev_addr", "02:51:4b:58:00:02" },
		{ "/functions/ecm.usb0/host_addr", "02:51:4b:58:00:01" } };
	static const char dhcp[] = "interface usb0\nstart " USB_PC "\nend " USB_PC "\nmax_leases 1\n"
		"lease_file " RUN "/leases\noption subnet 255.255.255.0\noption lease 86400\n";
	char udc[128] = "";
	struct dirent *e;
	DIR *d;

	if (mkdir(P("/config"), 0755) && errno != EEXIST)
		return "no folder for the USB set-up";
	if (mount("configfs", P("/config"), "configfs", MS_NOSUID | MS_NODEV | MS_NOEXEC, NULL) && errno != EBUSY)
		return "this kernel has no USB set-up (configfs)";
	for (size_t i = 0; i < sizeof dirs / sizeof *dirs; i++)
		if (mkdir(P(G "%s", dirs[i]), 0755) && errno != EEXIST)
			return "this kernel has no USB network adapter";
	for (size_t i = 0; i < sizeof vals / sizeof *vals; i++)
		if (!put(P(G "%s", vals[i][0]), vals[i][1]))
			return "the USB set-up failed";
	if (symlink(P(G "/functions/ecm.usb0"), P(G "/configs/c.1/ecm.usb0")) && errno != EEXIST)
		return "the USB set-up failed";
	for (int t = 0; t < 100 && !*udc; t++) {
		if ((d = opendir(P("/sys/class/udc")))) {
			while ((e = readdir(d)))
				if (e->d_name[0] != '.')
					snprintf(udc, sizeof udc, "%.120s", e->d_name);
			closedir(d);
		}
		if (!*udc)
			usleep(100000);
	}
	if (!*udc)
		return "no USB controller within 10 s";
	if (!put(P(G "/UDC"), udc))
		return "the USB controller refused";
	if (!address("usb0"))
		return "the USB network has no address";
	save(P(RUN "/leases"), "", 0);
	save(P(RUN "/dhcp.conf"), dhcp, sizeof dhcp - 1);
	run_wait((char *[]){ "/bin/busybox", "udhcpd", RUN "/dhcp.conf", NULL }, 5);
	say("USB: %s, %s", udc, USB_SELF);
	return NULL;
}

int usb_listen(int port)
{
	struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(port) };
	int s = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0), one = 1;

	inet_pton(AF_INET, USB_SELF, &a.sin_addr);      // never on every address
	setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
	if (s >= 0 && (bind(s, (struct sockaddr *)&a, sizeof a) || listen(s, 4))) {
		close(s);
		s = -1;
	}
	return s;
}
