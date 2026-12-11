# SPDX-License-Identifier: GPL-3.0-or-later
SUMMARY = "The streaming client's lobby on the panel"
DESCRIPTION = "Starts the WiVRn client's lobby for a headset that brought itself up (userspace/wivrn/lobby)."
HOMEPAGE = "https://github.com/Mac898/OQVR"
LICENSE = "GPL-3.0-or-later"
LIC_FILES_CHKSUM = "file://lobby;beginline=2;endline=2;md5=eb6d9f9bdbcd341cc34277a457d9862d"

FILESEXTRAPATHS:prepend := "${OQVR_TOP}/userspace/wivrn:"
SRC_URI = "file://lobby"
S = "${UNPACKDIR}"

inherit oqvr-deploy allarch

do_configure[noexec] = "1"
do_compile[noexec] = "1"

do_install() {
	install -D -m 0755 ${S}/lobby ${D}/opt/oqvr/lobby
}

FILES:${PN} = "/opt/oqvr/lobby"
OQVR_DEPLOY_FILES = "/opt/oqvr/lobby"
