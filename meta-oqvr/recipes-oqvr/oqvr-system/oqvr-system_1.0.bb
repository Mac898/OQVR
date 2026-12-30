# SPDX-License-Identifier: GPL-3.0-or-later
SUMMARY = "Stage 2's own programs: the services, the bring-up verbs, the return, the power key, the menus"
DESCRIPTION = "Stage 2's shell programs of initramfs/ (oqvr-service, oqvr-return, oqvr-bringup, oqvr-client, \
oqvr-status, oqvr-report, oqvr-sleep, oqvr-sleepkey, oqvr-ctrlcal, \
oqvr-wifi-ps, oqvr-logcap) in /usr/bin and the libraries they share with \
stage 1's own programs (initramfs/lib) in /usr/lib/oqvr; the power key's daemon oqvr-sleepd and the menus' \
backend oqvr-menud built for the image's glibc; the kernel-log patterns; the optics maker and lens profile; \
Bluetooth's start script and WirePlumber setting; the read-write volume tool oqvr-rwvol and the \
copier of the session's logs onto it, oqvr-logsave; the applications' root's set manager oqvr-apps; the Wi-Fi lease script. \
The units that run them: oqvr-units."
LICENSE = "GPL-2.0-only & GPL-3.0-or-later"
LIC_FILES_CHKSUM = "file://${COMMON_LICENSE_DIR}/GPL-2.0-only;md5=801f80980d171dd6425610833a22dbe6 \
    file://${COMMON_LICENSE_DIR}/GPL-3.0-or-later;md5=1c76c4cc354acaac30ed4d5eefea7245"

FILESEXTRAPATHS:prepend := "${OQVR_TOP}:"
SRC_URI = "file://initramfs;subdir=oqvr file://userspace/monado/make_optics.py;subdir=oqvr \
    file://userspace/monado/lens-profile.json;subdir=oqvr file://rootfs/bt;subdir=oqvr \
    file://rootfs/rwvol;subdir=oqvr file://rootfs/logsave;subdir=oqvr \
    file://rootfs/apps;subdir=oqvr \
    file://rootfs/udhcpc;subdir=oqvr file://userspace/slam/oqvr-tcal;subdir=oqvr"
S = "${UNPACKDIR}/oqvr"

OQVR_SCRIPTS = "oqvr-service oqvr-return oqvr-bringup oqvr-client oqvr-status oqvr-report oqvr-sleep oqvr-sleepkey \
    oqvr-ctrlcal oqvr-wifi-ps oqvr-logcap"
# The shell libraries stage 2's programs source (the same files stage 1's programs source from the initramfs).
OQVR_LIBS = "bringup.sh service.sh return.sh"
OQVR_CFLAGS = "-std=gnu11 -O2 -Wall -Wextra -Werror -Wno-unused-parameter"

do_compile() {
	for p in oqvr-sleepd oqvr-menud; do
		${CC} ${OQVR_CFLAGS} ${CFLAGS} ${LDFLAGS} -o ${B}/$p ${S}/initramfs/$p.c
	done
	${CC} ${OQVR_CFLAGS} ${CFLAGS} ${LDFLAGS} -o ${B}/oqvr-rwvol ${S}/rootfs/rwvol/oqvr-rwvol.c
	${CC} ${OQVR_CFLAGS} ${CFLAGS} ${LDFLAGS} -o ${B}/oqvr-logsave ${S}/rootfs/logsave/oqvr-logsave.c
}

do_install() {
	install -d ${D}${bindir} ${D}${sysconfdir} ${D}${datadir}/oqvr-optics
	for p in ${OQVR_SCRIPTS}; do
		head -n 1 ${S}/initramfs/$p | grep -qx '#!/bin/sh' || bbfatal "$p: not a /bin/sh program"
		install -m 0755 ${S}/initramfs/$p ${D}${bindir}/$p
	done
	install -m 0755 ${B}/oqvr-sleepd ${B}/oqvr-menud ${D}${bindir}/
	install -d ${D}${nonarch_libdir}/oqvr
	for l in ${OQVR_LIBS}; do
		head -n 1 ${S}/initramfs/lib/$l | grep -q '^# SPDX-License-Identifier: ' || bbfatal "lib/$l: not a sourced library"
		install -m 0644 ${S}/initramfs/lib/$l ${D}${nonarch_libdir}/oqvr/$l
	done
	install -m 0644 ${S}/initramfs/klog-patterns ${D}${sysconfdir}/klog-patterns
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
	# The applications' root: its set manager, the check of what is added, opkg's configuration, its feed's (not in use yet)
	# and its runner.
	install -m 0755 ${S}/rootfs/apps/oqvr-apps ${S}/rootfs/apps/oqvr-apps-check ${S}/rootfs/apps/oqvr-launch \
		${S}/rootfs/apps/oqvr-programs ${D}${bindir}/
	install -d ${D}${datadir}/oqvr-apps
	install -m 0644 ${S}/rootfs/apps/opkg.conf ${S}/rootfs/apps/feed.conf ${S}/rootfs/apps/opkg-run \
		${D}${datadir}/oqvr-apps/
	# The tracking calibration checker the bring-up's tcal stage runs.
	install -D -m 0755 ${S}/userspace/slam/oqvr-tcal ${D}/opt/oqvr/bin/oqvr-tcal
	# The Wi-Fi interface's lease: its address, default route and DNS servers.
	install -D -m 0755 ${S}/rootfs/udhcpc/wlan-lease.script ${D}/usr/local/share/udhcpc/wlan-lease.script
}

do_install[postfuncs] += "oqvr_rwvol_selftest"
oqvr_rwvol_selftest() {
	# The pure parts on the build host: the same source built natively.
	${BUILD_CC} ${OQVR_CFLAGS} -o ${B}/oqvr-rwvol-native ${S}/rootfs/rwvol/oqvr-rwvol.c
	${B}/oqvr-rwvol-native --selftest
}

FILES:${PN} = "${bindir} ${nonarch_libdir}/oqvr ${sysconfdir} ${datadir}/oqvr-optics ${datadir}/oqvr-apps /usr/local ${localstatedir}/lib/bluetooth /opt/oqvr/bin"
# The Python split packages the programs above import beyond python3-core: json (oqvr-tcal, make_optics.py), compression
# and shell (oqvr-apps-check reads package files).
# The optics stage runs make_optics.py with the image's own python3. iw: oqvr-wifi-ps.
RDEPENDS:${PN} = "busybox iw util-linux-flock python3-core python3-json python3-compression python3-shell oqvr-netguard"
