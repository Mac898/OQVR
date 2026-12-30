# SPDX-License-Identifier: GPL-3.0-or-later
SUMMARY = "Stage 2's own programs: the services, the bring-up verbs, the return, the power key, the menus"
DESCRIPTION = "Stage 2's shell programs of initramfs/ (oqvr-service, oqvr-return, oqvr-bringup, oqvr-client, \
oqvr-status, oqvr-report, oqvr-sleep, oqvr-sleepkey, oqvr-ctrlcal, \
oqvr-wifi-ps, oqvr-logcap) in /usr/bin and the libraries they share with \
stage 1's own programs (initramfs/lib) in /usr/lib/oqvr; the power key's daemon oqvr-sleepd and the menus' \
backend oqvr-menud and its Wi-Fi program oqvr-wifi (NetworkManager's client) built for the image's glibc; the kernel-log patterns; the optics maker and lens profile; \
Bluetooth's start script and WirePlumber setting; the read-write volume tool oqvr-rwvol and the \
copier of the session's logs onto it, oqvr-logsave; the installer of the programs' packages (oqvr-packages); the Wi-Fi lease script. \
The units that run them: oqvr-units."
LICENSE = "GPL-2.0-only & GPL-3.0-or-later"
LIC_FILES_CHKSUM = "file://${COMMON_LICENSE_DIR}/GPL-2.0-only;md5=801f80980d171dd6425610833a22dbe6 \
    file://${COMMON_LICENSE_DIR}/GPL-3.0-or-later;md5=1c76c4cc354acaac30ed4d5eefea7245"

FILESEXTRAPATHS:prepend := "${OQVR_TOP}:"
SRC_URI = "file://initramfs;subdir=oqvr file://userspace/monado/make_optics.py;subdir=oqvr \
    file://userspace/monado/lens-profile.json;subdir=oqvr file://rootfs/bt;subdir=oqvr \
    file://rootfs/rwvol;subdir=oqvr file://rootfs/logsave;subdir=oqvr \
    file://rootfs/apps;subdir=oqvr file://apk/firmware.txt;subdir=oqvr file://rootfs/state;subdir=oqvr \
    file://rootfs/udhcpc;subdir=oqvr file://userspace/slam/oqvr-tcal;subdir=oqvr"
S = "${UNPACKDIR}/oqvr"

OQVR_SCRIPTS = "oqvr-service oqvr-return oqvr-bringup oqvr-client oqvr-status oqvr-report oqvr-sleep oqvr-sleepkey \
    oqvr-ctrlcal oqvr-wifi-ps oqvr-logcap"
# The shell libraries stage 2's programs source (the same files stage 1's programs source from the initramfs).
OQVR_LIBS = "bringup.sh service.sh return.sh"
OQVR_CFLAGS = "-std=gnu11 -O2 -Wall -Wextra -Werror -Wno-unused-parameter"

# sd-bus, for oqvr-wifi.
DEPENDS = "systemd"
inherit pkgconfig

do_compile() {
	for p in oqvr-sleepd oqvr-menud; do
		${CC} ${OQVR_CFLAGS} ${CFLAGS} ${LDFLAGS} -o ${B}/$p ${S}/initramfs/$p.c
	done
	${CC} ${OQVR_CFLAGS} ${CFLAGS} ${LDFLAGS} -o ${B}/oqvr-wifi ${S}/initramfs/oqvr-wifi.c $(pkg-config --cflags --libs libsystemd)
	${CC} ${OQVR_CFLAGS} ${CFLAGS} ${LDFLAGS} -o ${B}/oqvr-rwvol ${S}/rootfs/rwvol/oqvr-rwvol.c
	${CC} ${OQVR_CFLAGS} ${CFLAGS} ${LDFLAGS} -o ${B}/oqvr-logsave ${S}/rootfs/logsave/oqvr-logsave.c
}

do_install() {
	install -d ${D}${bindir} ${D}${sysconfdir} ${D}${datadir}/oqvr-optics
	for p in ${OQVR_SCRIPTS}; do
		head -n 1 ${S}/initramfs/$p | grep -qx '#!/bin/sh' || bbfatal "$p: not a /bin/sh program"
		install -m 0755 ${S}/initramfs/$p ${D}${bindir}/$p
	done
	install -m 0755 ${B}/oqvr-sleepd ${B}/oqvr-menud ${B}/oqvr-wifi ${D}${bindir}/
	install -d ${D}${nonarch_libdir}/oqvr
	for l in ${OQVR_LIBS}; do
		head -n 1 ${S}/initramfs/lib/$l | grep -q '^# SPDX-License-Identifier: ' || bbfatal "lib/$l: not a sourced library"
		install -m 0644 ${S}/initramfs/lib/$l ${D}${nonarch_libdir}/oqvr/$l
	done
	install -m 0644 ${S}/initramfs/klog-patterns ${D}${sysconfdir}/klog-patterns
	# The firmware this image was tested with, for stage 1 on a start without the app
	install -m 0644 ${S}/apk/firmware.txt ${D}${nonarch_libdir}/oqvr/firmware.txt
	install -m 0644 ${S}/userspace/monado/make_optics.py ${S}/userspace/monado/lens-profile.json \
		${D}${datadir}/oqvr-optics/
	# Bluetooth: oqvr-bt starts bluetoothd itself; oqvr-sound is the sound server's unit's program. The link below leads to the pairings: a
	# directory on the read-write volume when it is mounted, else RAM (oqvr-bt decides at each start).
	install -D -m 0755 ${S}/rootfs/bt/oqvr-bt ${D}/usr/local/sbin/oqvr-bt
	install -m 0755 ${S}/rootfs/bt/oqvr-sound ${D}/usr/local/sbin/oqvr-sound
	install -D -m 0644 ${S}/rootfs/bt/main.conf ${D}/usr/local/share/oqvr-bt/main.conf
	install -D -m 0644 ${S}/rootfs/bt/50-oqvr-bluetooth.conf \
		${D}${sysconfdir}/wireplumber/wireplumber.conf.d/50-oqvr-bluetooth.conf
	install -d ${D}${localstatedir}/lib
	ln -s /run/bluetooth ${D}${localstatedir}/lib/bluetooth
	# The read-write volume: root only. Its mke2fs and e2fsck: the image's postprocess (oqvr-image).
	install -D -m 0700 ${B}/oqvr-rwvol ${D}/usr/local/sbin/oqvr-rwvol
	install -D -m 0700 ${B}/oqvr-logsave ${D}/usr/local/sbin/oqvr-logsave
	# A start without the app: the state partition with its PIN and lock, the settings, the earlier starts' logs. Root
	# only. Its cryptsetup: the image's postprocess (oqvr-image).
	for p in oqvr-state oqvr-settings oqvr-sessions; do
		install -m 0700 ${S}/rootfs/state/$p ${D}/usr/local/sbin/$p
	done
	# The programs, which are packages in a folder of the headset's storage: their installer, the check of other people's
	# packages, opkg's configuration, its feed's and its runner; the way to the feed (feed-get) and
	# the feed's public key, from package-key-new.sh, without which the menu offers no updates; the folder's mount
	# point; the directory in it where systemd finds the
	# programs' units; the programs that the image's own call by these names; the mount point of the user's SteamVR.
	install -m 0755 ${S}/rootfs/apps/oqvr-packages ${S}/rootfs/apps/oqvr-packages-check ${S}/rootfs/apps/oqvr-launch \
		${S}/rootfs/apps/oqvr-programs ${D}${bindir}/
	install -d ${D}${nonarch_libdir}/oqvr/packages ${D}/opt/oqvr ${D}/opt/steamvr ${D}/usr/local/lib/systemd
	install -m 0644 ${S}/rootfs/apps/opkg.conf ${S}/rootfs/apps/feed.conf ${S}/rootfs/apps/opkg-run \
		${S}/rootfs/apps/feed-get ${D}${nonarch_libdir}/oqvr/packages/
	if [ -e ${S}/rootfs/apps/feed.gpg ]; then
		install -m 0644 ${S}/rootfs/apps/feed.gpg ${D}${nonarch_libdir}/oqvr/packages/
	else
		bbwarn "no rootfs/apps/feed.gpg: the headset takes no updates from the package feed"
	fi
	ln -s /opt/oqvr/lib/systemd/system ${D}/usr/local/lib/systemd/system
	for p in oqvr-steamvr oqvr-wayvr oqvr-open; do ln -s /opt/oqvr/bin/$p ${D}${bindir}/$p; done
	# The tracking calibration checker the bring-up's tcal stage runs.
	install -D -m 0755 ${S}/userspace/slam/oqvr-tcal ${D}${nonarch_libdir}/oqvr/bin/oqvr-tcal
	# The Wi-Fi interface's lease: its address, default route and DNS servers.
	install -D -m 0755 ${S}/rootfs/udhcpc/wlan-lease.script ${D}/usr/local/share/udhcpc/wlan-lease.script
}

do_install[postfuncs] += "oqvr_rwvol_selftest"
oqvr_rwvol_selftest() {
	# The pure parts on the build host: the same source built natively.
	${BUILD_CC} ${OQVR_CFLAGS} -o ${B}/oqvr-rwvol-native ${S}/rootfs/rwvol/oqvr-rwvol.c
	${B}/oqvr-rwvol-native --selftest
}

FILES:${PN} = "${bindir} ${nonarch_libdir}/oqvr ${sysconfdir} ${datadir}/oqvr-optics /opt/oqvr /opt/steamvr /usr/local ${localstatedir}/lib/bluetooth"
# The Python split packages the programs above import beyond python3-core: json (oqvr-tcal, make_optics.py), compression
# and shell (oqvr-packages-check reads package files, feed-get), crypt (hashlib, feed-get). feed-get and opkg-run also run gpg, which opkg brings.
# The optics stage runs make_optics.py with the image's own python3. iw: oqvr-wifi-ps.
# python3-crypt (hashlib) and python3-zoneinfo: rootfs/state. The time zones without tzdata's two further copies of them.
OQVR_ZONES = "tzdata-core tzdata-africa tzdata-americas tzdata-antarctica tzdata-arctic tzdata-asia tzdata-atlantic \
    tzdata-australia tzdata-europe tzdata-pacific"
RDEPENDS:${PN} = "busybox iw util-linux-flock python3-core python3-json python3-compression python3-shell \
    python3-crypt python3-zoneinfo ${OQVR_ZONES} curl ca-certificates opkg oqvr-netguard"
