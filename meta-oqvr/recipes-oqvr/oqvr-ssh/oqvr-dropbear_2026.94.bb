# SPDX-License-Identifier: GPL-3.0-or-later
SUMMARY = "Static dropbear and dropbearkey for the headset's SSH bundle"
DESCRIPTION = "Dropbear with the bundle's compile-time options (userspace/ssh/localoptions.h: ed25519 only, no \
forwarding, no PAM, no SFTP), from the release tarball userspace/ssh/SOURCES pins, as userspace/ssh/in-container.sh \
builds it. Not the distribution's dropbear package: this one only feeds the oqvr-ssh bundle."
HOMEPAGE = "https://matt.ucc.asn.au/dropbear/dropbear.html"
LICENSE = "MIT & BSD-3-Clause & BSD-2-Clause & WTFPL & Unlicense"
LIC_FILES_CHKSUM = " \
    file://LICENSE;md5=25cf44512b7bc8966a48b6b1a9b7605f \
    file://libtomcrypt/LICENSE;md5=71baacc459522324ef3e2b9e052e8180 \
    file://libtommath/LICENSE;md5=23e7e0a32e53a2b1d35f5fd9ef053402 \
"

FILESEXTRAPATHS:prepend := "${OQVR_TOP}/userspace/ssh:"
SRC_URI = " \
    https://matt.ucc.asn.au/dropbear/releases/dropbear-${PV}.tar.bz2 \
    file://localoptions.h \
"
# The sha256 of userspace/ssh/SOURCES.
SRC_URI[sha256sum] = "e098034a843699200c8c977a991fff73159735bf795d5f72ef672c41a6b1ae81"
S = "${UNPACKDIR}/dropbear-${PV}"
B = "${S}"
# crypt() for root's password hash, linked statically (libxcrypt's static library: recipes-core/libxcrypt).
DEPENDS = "virtual/crypt"

do_configure() {
	cp ${UNPACKDIR}/localoptions.h ${S}/localoptions.h
	./configure --build=${BUILD_SYS} --host=${HOST_SYS} --enable-static --disable-zlib --disable-pam \
		--disable-syslog --disable-lastlog --disable-utmp --disable-utmpx --disable-wtmp --disable-wtmpx \
		--disable-loginfunc --disable-pututline --disable-pututxline --enable-bundled-libtom
}

do_compile() {
	oe_runmake PROGRAMS="dropbear dropbearkey" STATIC=1
}

# Stripped as the bundle carries them; the oqvr-ssh recipe takes them from the sysroot.
do_install() {
	install -d ${D}${datadir}/oqvr-ssh-bin
	for x in dropbear dropbearkey; do
		${STRIP} -o ${D}${datadir}/oqvr-ssh-bin/$x ${B}/$x
		chmod 0755 ${D}${datadir}/oqvr-ssh-bin/$x
	done
}

FILES:${PN} = "${datadir}/oqvr-ssh-bin"
INHIBIT_PACKAGE_STRIP = "1"
INHIBIT_PACKAGE_DEBUG_SPLIT = "1"
INHIBIT_SYSROOT_STRIP = "1"
INSANE_SKIP:${PN} += "already-stripped"
