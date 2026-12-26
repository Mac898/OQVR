# SPDX-License-Identifier: GPL-3.0-or-later
SUMMARY = "The system menu's release check: is a newer release out?"
DESCRIPTION = "oqvr-update-check and its units (userspace/oqvr-update): one HTTPS GET of the public repository's \
release feed when the user asks for it in the system menu, as an unprivileged transient user; the result is a line \
the menu daemon shows. Nothing is downloaded or installed."
HOMEPAGE = "https://github.com/Mac898/OQVR"
LICENSE = "GPL-3.0-or-later"
LIC_FILES_CHKSUM = "file://oqvr-update-check;beginline=2;endline=2;md5=eb6d9f9bdbcd341cc34277a457d9862d"

FILESEXTRAPATHS:prepend := "${OQVR_TOP}/userspace/oqvr-update:"
SRC_URI = "file://oqvr-update-check file://oqvr-update-check.service file://oqvr-update-check.path"
S = "${UNPACKDIR}"

# The running release's version, which the check compares with the releases out: MAJOR.MINOR[.PATCH][-preN]. A
# published build sets it (for example "0.6.0-pre12"); left at the distro's MAJOR.MINOR, only a newer series counts.
OQVR_RELEASE_VERSION ??= "${DISTRO_VERSION}"

inherit allarch features_check
REQUIRED_DISTRO_FEATURES = "systemd"

do_configure[noexec] = "1"
do_compile[noexec] = "1"

do_install() {
	echo '${OQVR_RELEASE_VERSION}' | grep -Eqx '[0-9]+\.[0-9]+(\.[0-9]+)?(-pre[0-9]+)?' \
		|| bbfatal "OQVR_RELEASE_VERSION '${OQVR_RELEASE_VERSION}' is not MAJOR.MINOR[.PATCH][-preN]"
	install -D -m 0755 ${S}/oqvr-update-check ${D}${bindir}/oqvr-update-check
	install -d ${D}${datadir}/oqvr-update
	echo '${OQVR_RELEASE_VERSION}' > ${D}${datadir}/oqvr-update/version
	u=${D}${systemd_system_unitdir}
	install -D -m 0644 ${S}/oqvr-update-check.service $u/oqvr-update-check.service
	install -m 0644 ${S}/oqvr-update-check.path $u/oqvr-update-check.path
	# Enabled with stage 2 (its [Install] section, made here: the root image is read-only).
	install -d $u/oqvr-stage2.target.wants
	ln -sf ../oqvr-update-check.path $u/oqvr-stage2.target.wants/oqvr-update-check.path
}

FILES:${PN} = "${bindir}/oqvr-update-check ${datadir}/oqvr-update ${systemd_system_unitdir}"
RDEPENDS:${PN} = "python3-core curl ca-certificates"
