# SPDX-License-Identifier: GPL-3.0-or-later
SUMMARY = "uMTP-Responder: files over USB for the PC's file manager (MTP)"
DESCRIPTION = "Linked statically, because oqvr-files runs it where it sees no file but the shared ones."
HOMEPAGE = "https://github.com/viveris/uMTP-Responder"
LICENSE = "GPL-3.0-or-later"
LIC_FILES_CHKSUM = "file://LICENSE;md5=d32239bcb673463ab874e80d47fae504 \
                    file://src/umtprd.c;beginline=1;endline=19;md5=34901a63bad2a7664ac5002668ad05ac"

SRC_URI = "git://github.com/viveris/uMTP-Responder.git;protocol=https;branch=master;tag=umtprd-${PV} \
           file://0001-FunctionFS-a-Windows-descriptor-and-packets-of-the-r.patch \
           file://0002-No-answer-to-a-host-that-is-gone.patch"
SRCREV = "c79faa212108cce4909ab28dfafe6abca82d2d1c"
B = "${S}"

# Its Makefile adds to these; USB 3 is off in its own settings
CFLAGS:append = " -DCONFIG_USB_SS_SUPPORT=1"
LDFLAGS:append:class-target = " -static-pie"
# With the loader the PC's tools ask for, a static-pie does not start
LDFLAGS:append:class-native = " -static -no-pie"

do_compile() {
	oe_runmake
}

do_install() {
	install -D -m 0755 ${B}/umtprd ${D}${libexecdir}/oqvr-usb/umtprd
}

FILES:${PN} = "${libexecdir}/oqvr-usb/umtprd"
# Its Makefile strips it
INSANE_SKIP:${PN} += "already-stripped"

# The PC's build of it is for tests
BBCLASSEXTEND = "native"
