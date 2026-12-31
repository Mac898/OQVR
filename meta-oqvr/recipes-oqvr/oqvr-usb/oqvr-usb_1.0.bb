# SPDX-License-Identifier: GPL-3.0-or-later
SUMMARY = "What the menu's \"Connect to PC\" switches on: USB interfaces beside the network link"
DESCRIPTION = "oqvr-usbd, oqvr-usb-gadget, oqvr-usb-switch and oqvr-usb-helper (userspace/oqvr-usb). Without oqvr-store, \
which is in no image yet, the helper reaches no storage."
HOMEPAGE = "https://github.com/Mac898/OQVR"
LICENSE = "GPL-3.0-or-later"
LIC_FILES_CHKSUM = "file://oqvr-usb/oqvr-usb-switch;beginline=2;endline=2;md5=eb6d9f9bdbcd341cc34277a457d9862d"

FILESEXTRAPATHS:prepend := "${OQVR_TOP}/userspace:${OQVR_TOP}/installer:"
SRC_URI = "file://oqvr-usb/oqvr-usbd.c file://oqvr-usb/oqvr-usb-gadget file://oqvr-usb/oqvr-usb-switch \
    file://oqvr-usb/oqvr-usb-helper file://headset/sha256.c file://headset/sha256.h"
S = "${UNPACKDIR}"
B = "${WORKDIR}/build"

do_configure[noexec] = "1"

# In the repository the other source is in another folder
do_compile() {
	cp ${S}/headset/sha256.c ${S}/headset/sha256.h ${B}/
	sed 's|"../../installer/headset/sha256.h"|"sha256.h"|' ${S}/oqvr-usb/oqvr-usbd.c > ${B}/oqvr-usbd.c
	${CC} ${CFLAGS} ${LDFLAGS} -Wall -static-pie -pthread -o ${B}/oqvr-usbd ${B}/oqvr-usbd.c ${B}/sha256.c
}

do_install() {
	install -d ${D}${libexecdir}/oqvr-usb
	install -m 0755 ${B}/oqvr-usbd ${S}/oqvr-usb/oqvr-usb-gadget ${S}/oqvr-usb/oqvr-usb-switch ${S}/oqvr-usb/oqvr-usb-helper \
		${D}${libexecdir}/oqvr-usb/
}

FILES:${PN} = "${libexecdir}/oqvr-usb"
RDEPENDS:${PN} = "oqvr-files"
