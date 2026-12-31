# SPDX-License-Identifier: GPL-3.0-or-later
SUMMARY = "The user's shared folder in the PC's file manager, over USB (MTP)"
DESCRIPTION = "oqvr-files (userspace/oqvr-files), which oqvr-usb-gadget starts beside the USB network link and which \
confines uMTP-Responder. Nothing \
starts it by itself."
HOMEPAGE = "https://github.com/Mac898/OQVR"
LICENSE = "GPL-3.0-or-later"
LIC_FILES_CHKSUM = "file://oqvr-files;beginline=2;endline=2;md5=eb6d9f9bdbcd341cc34277a457d9862d"

FILESEXTRAPATHS:prepend := "${OQVR_TOP}/userspace/oqvr-files:"
SRC_URI = "file://oqvr-files"
S = "${UNPACKDIR}"

inherit allarch

do_configure[noexec] = "1"
do_compile[noexec] = "1"

do_install() {
	install -D -m 0755 ${S}/oqvr-files ${D}${libexecdir}/oqvr-usb/oqvr-files
}

FILES:${PN} = "${libexecdir}/oqvr-usb/oqvr-files"
RDEPENDS:${PN} = "python3-core python3-ctypes python3-resource umtp-responder"
