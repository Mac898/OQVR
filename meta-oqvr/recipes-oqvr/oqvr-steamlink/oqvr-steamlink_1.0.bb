# SPDX-License-Identifier: GPL-3.0-or-later
SUMMARY = "Steam Link on the headset: the launcher of the user's own SteamVR, its units, settings and sandbox"
DESCRIPTION = "oqvr-steamvr (userspace/steamlink): mounts the user's SteamVR image, the launch's read-only add-on \
image, at /opt/steamvr and runs SteamVR as the user steamvr in a sandbox, as an application of Monado's service. \
Also the library that shows Steam Link's client the network and the decoder's buffers (oqvr-linknet.c), our SteamVR settings and vrdevice_path for Steam Link's decoder query. No SteamVR file is \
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

OQVR_REV = "5"
OQVR_MONADO_DEBUG ?= "0"
inherit oqvr-program features_check
REQUIRED_DISTRO_FEATURES = "systemd"

do_configure[noexec] = "1"

do_compile() {
	${CC} ${CFLAGS} -std=gnu11 -Wall -Wextra -Werror -fPIC -shared ${LDFLAGS} -Wl,-soname,liboqvr-linknet.so \
		-o liboqvr-linknet.so ${S}/oqvr-linknet.c
	${CC} ${CFLAGS} -std=gnu11 -Wall -Wextra -Werror -fPIC -shared ${LDFLAGS} -Wl,-soname,liboqvr-marker.so \
		-o liboqvr-marker.so ${S}/oqvr-marker.c
}

do_install() {
	install -D -m 0755 ${S}/oqvr-steamvr ${D}${OQVR_PROGRAMS_DIR}/bin/oqvr-steamvr
	# The switch of Monado's debug series, only in a build that has it.
	if [ "${OQVR_MONADO_DEBUG}" = 1 ]; then
		sed -i 's/^DISPLAY_SWITCHES="/&OVRD_DISPLAY_DRAW_LOG /' ${D}${OQVR_PROGRAMS_DIR}/bin/oqvr-steamvr
		grep -q '^DISPLAY_SWITCHES="OVRD_DISPLAY_DRAW_LOG ' ${D}${OQVR_PROGRAMS_DIR}/bin/oqvr-steamvr || bbfatal "oqvr-steamvr: no list of switches"
	fi
	# The search for PCs from the system menu (oqvr-find-pcs.service).
	install -m 0755 ${S}/oqvr-find-pcs ${D}${OQVR_PROGRAMS_DIR}/bin/oqvr-find-pcs
	# The CPU and GPU readout the test verbs source.
	install -D -m 0644 ${S}/oqvr-readout ${D}${OQVR_PROGRAMS_DIR}/steamvr/oqvr-readout
	install -D -m 0755 ${B}/liboqvr-linknet.so ${D}${OQVR_PROGRAMS_DIR}/steamvr/lib/liboqvr-linknet.so
	install -D -m 0755 ${B}/liboqvr-marker.so ${D}${OQVR_PROGRAMS_DIR}/steamvr/lib/liboqvr-marker.so
	install -D -m 0755 ${S}/vrdevice_path ${D}${OQVR_PROGRAMS_DIR}/steamvr/bin/vrdevice_path
	install -D -m 0644 ${S}/steamvr.vrsettings ${D}${OQVR_PROGRAMS_DIR}/steamvr/share/steamvr.vrsettings
	# Steam Link's network drop-in, copied in by `oqvr-steamvr start link` (not active otherwise).
	install -D -m 0644 ${S}/oqvr-steamvr-wlan0.conf ${D}${OQVR_PROGRAMS_DIR}/steamvr/share/wlan0.conf
	u=${D}${OQVR_PROGRAMS_UNITDIR}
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
}

# The root image's: the user steamvr (oqvr-units), /usr/bin/oqvr-steamvr as a link to the launcher, and /opt/steamvr, the
# empty mount point (oqvr-system).
FILES:${PN} = "${OQVR_PROGRAMS_DIR}"
# chrt, taskset and uclampset: the placement unit (SteamVR's compositor on the prime core, real-time). stdbuf: Steam
# Link's client's output line by line.
RDEPENDS:${PN} = "oqvr-monado-steamvr oqvr-hellovr oqvr-lobby oqvr-netguard oqvr-base-api-1 util-linux-chrt util-linux-taskset \
    util-linux-uclampset coreutils-stdbuf python3-core python3-io"
