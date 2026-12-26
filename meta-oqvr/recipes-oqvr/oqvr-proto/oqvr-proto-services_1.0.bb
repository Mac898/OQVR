# SPDX-License-Identifier: GPL-3.0-or-later
SUMMARY = "Init split prototype (qemu): stand-ins for the stage-2 programs, the real return, the console journal"
LICENSE = "GPL-3.0-or-later"
LIC_FILES_CHKSUM = "file://${COMMON_LICENSE_DIR}/GPL-3.0-or-later;md5=1c76c4cc354acaac30ed4d5eefea7245"
FILESEXTRAPATHS:prepend := "${OQVR_TOP}/initramfs:"
SRC_URI = "file://oqvr-fake file://oqvr-proto-journal.conf file://oqvr-return file://lib/return.sh"
S = "${UNPACKDIR}"

inherit allarch features_check
REQUIRED_DISTRO_FEATURES = "systemd"

do_install() {
	install -d ${D}${bindir} ${D}${sysconfdir}/oqvr ${D}${systemd_unitdir}/journald.conf.d
	# The units run oqvr-service VERB and oqvr-bringup VERB: one stand-in for both, the verb picks its part.
	for p in oqvr-service oqvr-bringup; do
		install -m 0755 ${S}/oqvr-fake ${D}${bindir}/$p
	done
	install -m 0755 ${S}/oqvr-return ${D}${bindir}/oqvr-return
	install -D -m 0644 ${S}/lib/return.sh ${D}${nonarch_libdir}/oqvr/return.sh
	install -m 0644 ${S}/oqvr-proto-journal.conf ${D}${systemd_unitdir}/journald.conf.d/60-oqvr-proto.conf
	# The return script's prototype switch: log, power the VM off, never write /proc/oqvr_boot_warm_reset.
	echo "init split prototype: the return script logs and writes nothing to /proc" > ${D}${sysconfdir}/oqvr/proto
}
FILES:${PN} = "${bindir} ${nonarch_libdir}/oqvr ${sysconfdir}/oqvr ${systemd_unitdir}/journald.conf.d"
RDEPENDS:${PN} = "oqvr-units"
