# SPDX-License-Identifier: GPL-3.0-or-later
SUMMARY = "The streaming client's lobby on the panel"
DESCRIPTION = "Starts the WiVRn client's lobby for a headset that brought itself up (userspace/wivrn/lobby), and what \
the client's sandbox needs of the image: its user and groups, the drop-in of its unit, the device nodes' groups and \
the receive buffer's limit."
HOMEPAGE = "https://github.com/Mac898/OQVR"
LICENSE = "GPL-3.0-or-later"
LIC_FILES_CHKSUM = "file://lobby;beginline=2;endline=2;md5=eb6d9f9bdbcd341cc34277a457d9862d"

FILESEXTRAPATHS:prepend := "${OQVR_TOP}/userspace/wivrn:"
SRC_URI = "file://lobby file://oqvr-wivrn-sandbox.conf file://oqvr-wivrn.rules file://oqvr-wivrn-sysctl.conf"
S = "${UNPACKDIR}"

inherit oqvr-program oqvr-deploy allarch useradd features_check
REQUIRED_DISTRO_FEATURES = "systemd"

# The client's user: no login, no home (oqvr-wv-run sets HOME in RAM). The groups of the sandbox's devices.
USERADD_PACKAGES = "${PN}-units"
GROUPADD_PARAM:${PN}-units = "--system render; --system oqvr-decode; --system oqvr-mic; --system oqvr-hid"
USERADD_PARAM:${PN}-units = "--system --no-create-home --home-dir /nonexistent --shell /sbin/nologin \
    --user-group --groups render,oqvr-decode,oqvr-hid wivrn"

do_configure[noexec] = "1"
do_compile[noexec] = "1"

do_install() {
	install -D -m 0755 ${S}/lobby ${D}/opt/oqvr/lobby
	install -D -m 0644 ${S}/oqvr-wivrn-sandbox.conf ${D}${systemd_system_unitdir}/oqvr-wivrn.service.d/sandbox.conf
	install -D -m 0644 ${S}/oqvr-wivrn.rules ${D}${nonarch_libdir}/udev/rules.d/60-oqvr-wivrn.rules
	install -D -m 0644 ${S}/oqvr-wivrn-sysctl.conf ${D}${nonarch_libdir}/sysctl.d/50-oqvr-wivrn.conf
}

# The sandbox belongs to the root image: the client must never start without it, whatever the programs' folder holds.
PACKAGES =+ "${PN}-units"
FILES:${PN}-units = "${systemd_system_unitdir} ${nonarch_libdir}/udev/rules.d ${nonarch_libdir}/sysctl.d"
RDEPENDS:${PN}-units = "systemd"
FILES:${PN} = "/opt/oqvr/lobby"
OQVR_DEPLOY_FILES = "/opt/oqvr/lobby"
