# SPDX-License-Identifier: GPL-3.0-or-later
SUMMARY = "Refuses third-party programs the system's network while the network filter is not loaded"
DESCRIPTION = "userspace/netguard: oqvr-netguard, run by the units and launchers of Steam, games and SteamVR before \
they start: it checks in the kernel that the filter keeps all but root off the USB development shell."
HOMEPAGE = "https://github.com/Mac898/OQVR"
LICENSE = "GPL-3.0-or-later"
LIC_FILES_CHKSUM = "file://oqvr-netguard;beginline=2;endline=2;md5=eb6d9f9bdbcd341cc34277a457d9862d"

FILESEXTRAPATHS:prepend := "${OQVR_TOP}/userspace/netguard:"
SRC_URI = "file://oqvr-netguard"
S = "${UNPACKDIR}"

do_configure[noexec] = "1"
do_compile[noexec] = "1"

do_install() {
	install -D -m 0755 ${S}/oqvr-netguard ${D}${bindir}/oqvr-netguard
}

# Its nft.
RDEPENDS:${PN} = "oqvr-ssh"
