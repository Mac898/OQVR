# SPDX-License-Identifier: GPL-3.0-or-later
SUMMARY = "Steam Link on the headset: the launcher of the user's own SteamVR, its units, settings and sandbox"
DESCRIPTION = "oqvr-steamvr (userspace/steamlink): mounts the user's SteamVR image, the launch's read-only add-on \
image, at /opt/steamvr and runs SteamVR as the user steamvr in a sandbox, as an application of Monado's service. \
Also the library that shows Steam Link's client the network and the decoder's buffers (oqvr-linknet.c), our SteamVR settings, vrdevice_path for Steam Link's decoder query and the empty mount point. No SteamVR file is \
part of it."
HOMEPAGE = "https://github.com/Mac898/OQVR"
LICENSE = "GPL-3.0-or-later"
LIC_FILES_CHKSUM = "file://oqvr-steamvr;beginline=2;endline=2;md5=eb6d9f9bdbcd341cc34277a457d9862d"

FILESEXTRAPATHS:prepend := "${OQVR_TOP}/userspace/steamlink:"
UNITS = "oqvr-steamvr-image.service oqvr-steamvr.service oqvr-steamvr-hellovr.service \
    oqvr-steamvr-place.service oqvr-steamvr-vrlink.service oqvr-find-pcs.service oqvr-lobby-back.service oqvr-steamlink.service \
    oqvr-vr@.service"
SRC_URI = "file://oqvr-steamvr file://oqvr-readout file://oqvr-find-pcs file://oqvr-linknet.c file://oqvr-marker.c file://vrdevice_path file://steamvr.vrsettings \
    file://oqvr-steamvr-sandbox.conf \
    file://oqvr-steamvr-wlan0.conf \
    ${@' '.join('file://' + u for u in d.getVar('UNITS').split())}"
S = "${UNPACKDIR}"

inherit useradd features_check
REQUIRED_DISTRO_FEATURES = "systemd"

# SteamVR's user: no login, no home on storage (its home is in RAM under /run/oqvr-steamvr), the render group for
# the GPU's render node and nothing else.
USERADD_PACKAGES = "${PN}-units"
GROUPADD_PARAM:${PN}-units = "--system render; --system oqvr-decode"
USERADD_PARAM:${PN}-units = "--system --no-create-home --home-dir /run/oqvr-steamvr --shell /sbin/nologin \
    --user-group --groups render steamvr"

do_configure[noexec] = "1"

do_compile() {
	${CC} ${CFLAGS} -std=gnu11 -Wall -Wextra -Werror -fPIC -shared ${LDFLAGS} -Wl,-soname,liboqvr-linknet.so \
		-o liboqvr-linknet.so ${S}/oqvr-linknet.c
	${CC} ${CFLAGS} -std=gnu11 -Wall -Wextra -Werror -fPIC -shared ${LDFLAGS} -Wl,-soname,liboqvr-marker.so \
		-o liboqvr-marker.so ${S}/oqvr-marker.c
}

do_install() {
	install -D -m 0755 ${S}/oqvr-steamvr ${D}${bindir}/oqvr-steamvr
	# The search for PCs from the system menu (oqvr-find-pcs.service).
	install -m 0755 ${S}/oqvr-find-pcs ${D}${bindir}/oqvr-find-pcs
	# The CPU and GPU readout the test verbs source.
	install -D -m 0644 ${S}/oqvr-readout ${D}${nonarch_libdir}/oqvr/steamvr/oqvr-readout
	install -D -m 0755 ${B}/liboqvr-linknet.so ${D}${nonarch_libdir}/oqvr/steamvr/lib/liboqvr-linknet.so
	install -D -m 0755 ${B}/liboqvr-marker.so ${D}${nonarch_libdir}/oqvr/steamvr/lib/liboqvr-marker.so
	install -D -m 0755 ${S}/vrdevice_path ${D}${nonarch_libdir}/oqvr/steamvr/bin/vrdevice_path
	install -D -m 0644 ${S}/steamvr.vrsettings ${D}${datadir}/oqvr/steamvr/steamvr.vrsettings
	# Steam Link's network drop-in, copied in by `oqvr-steamvr start link` (not active otherwise).
	install -D -m 0644 ${S}/oqvr-steamvr-wlan0.conf ${D}${datadir}/oqvr/steamvr/wlan0.conf
	u=${D}${systemd_system_unitdir}
	install -d $u
	for f in ${UNITS}; do
		install -m 0644 ${S}/$f $u/
	done
	# One sandbox for SteamVR, its test application and Steam Link's client.
	for f in oqvr-steamvr.service oqvr-steamvr-hellovr.service oqvr-steamvr-vrlink.service; do
		install -D -m 0644 ${S}/oqvr-steamvr-sandbox.conf $u/$f.d/sandbox.conf
	done
	# Steam Link's client only ever runs in the system's network namespace (wlan0).
	install -D -m 0644 ${S}/oqvr-steamvr-wlan0.conf $u/oqvr-steamvr-vrlink.service.d/wlan0.conf
	# The mount point (the root is read-only).
	install -d -m 0755 ${D}/opt/steamvr
}

# The units, their sandbox and the user they run as belong to the root image: a package of their own, so that the
# programs' package brings no units and no systemd.
PACKAGES =+ "${PN}-units"
FILES:${PN}-units = "${systemd_system_unitdir}"
RDEPENDS:${PN}-units = "${PN} oqvr-netguard systemd"
FILES:${PN} = "${bindir}/oqvr-steamvr ${bindir}/oqvr-find-pcs ${nonarch_libdir}/oqvr/steamvr ${datadir}/oqvr/steamvr /opt/steamvr"
# chrt, taskset and uclampset: the placement unit (SteamVR's compositor on the prime core, real-time). stdbuf: Steam
# Link's client's output line by line.
RDEPENDS:${PN} = "oqvr-monado-steamvr oqvr-hellovr oqvr-lobby oqvr-base-api-1 util-linux-chrt util-linux-taskset \
    util-linux-uclampset coreutils-stdbuf python3-core python3-io"
