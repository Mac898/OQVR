# SPDX-License-Identifier: GPL-3.0-or-later
SUMMARY = "Static nft for the headset's SSH bundle (wlan0 ingress filter)"
DESCRIPTION = "nftables with libmnl and libnftnl linked in (mini-gmp, no CLI, no JSON, no xtables), from the release \
tarballs userspace/ssh/SOURCES pins, as userspace/ssh/in-container.sh builds it. The native build is the nft that \
lists the rule set at bundle time (oqvr-ssh)."
HOMEPAGE = "https://netfilter.org/projects/nftables/"
LICENSE = "GPL-2.0-only & LGPL-2.1-or-later"
LIC_FILES_CHKSUM = " \
    file://nftables-${PV}/COPYING;md5=81ec33bb3e47b460fc993ac768c74b62 \
    file://libnftnl-${LIBNFTNL_PV}/COPYING;md5=79808397c3355f163c012616125c9e26 \
    file://libmnl-${LIBMNL_PV}/COPYING;md5=4fbd65380cdd255951079008b364516c \
"

LIBMNL_PV = "1.0.5"
LIBNFTNL_PV = "1.3.2"
SRC_URI = " \
    https://www.netfilter.org/projects/libmnl/files/libmnl-${LIBMNL_PV}.tar.bz2;name=libmnl \
    https://www.netfilter.org/projects/libnftnl/files/libnftnl-${LIBNFTNL_PV}.tar.xz;name=libnftnl \
    https://www.netfilter.org/projects/nftables/files/nftables-${PV}.tar.xz;name=nftables \
"
# The sha256s of userspace/ssh/SOURCES.
SRC_URI[libmnl.sha256sum] = "274b9b919ef3152bfb3da3a13c950dd60d6e2bcd54230ffeca298d03b40d0525"
SRC_URI[libnftnl.sha256sum] = "c97abc3409f8fa396b4462b2bb7f147a3a47a4ddc97cfa0b2f18890c9cfde8b0"
SRC_URI[nftables.sha256sum] = "a6fbf060d8d4fff001517a2b94f356bb4366bfbf0ba366366f9d27cc38caa58f"
S = "${UNPACKDIR}"
B = "${WORKDIR}/build"
DEPENDS = "bison-native flex-native"

inherit pkgconfig

# The three are configured in order into a private prefix; nft links the two static libraries, and (target only) the
# C library statically too, so the binary runs on any root.
NFT_STATIC = "-all-static"
NFT_STATIC:class-native = ""

do_configure[noexec] = "1"

# The prefix is the one in-container.sh uses (nft's default include directory is under it); the libraries are
# staged under ${B}/stage, which pkg-config treats as their sysroot, so no build path ends up in the binary.
NFT_PREFIX = "/opt/nf"

do_compile() {
	st=${B}/stage
	rm -rf ${B}/src $st
	mkdir -p ${B}/src $st
	for t in libmnl-${LIBMNL_PV} libnftnl-${LIBNFTNL_PV} nftables-${PV}; do
		cp -a ${S}/$t ${B}/src/
	done
	export PKG_CONFIG_PATH=$st${NFT_PREFIX}/lib/pkgconfig PKG_CONFIG_LIBDIR=$st${NFT_PREFIX}/lib/pkgconfig
	export PKG_CONFIG_SYSROOT_DIR=$st
	for t in libmnl-${LIBMNL_PV} libnftnl-${LIBNFTNL_PV}; do
		cd ${B}/src/$t
		./configure --build=${BUILD_SYS} --host=${HOST_SYS} --prefix=${NFT_PREFIX} --enable-static --disable-shared
		oe_runmake
		oe_runmake install DESTDIR=$st
		# libtool archives would point the next link at the prefix itself
		rm -f $st${NFT_PREFIX}/lib/*.la
	done
	cd ${B}/src/nftables-${PV}
	./configure --build=${BUILD_SYS} --host=${HOST_SYS} --prefix=${NFT_PREFIX} --enable-static --disable-shared \
		--with-mini-gmp --without-cli --without-json --without-xtables --disable-man-doc --disable-python
	oe_runmake LDFLAGS="${LDFLAGS} ${NFT_STATIC}"
}

nft_binary() {
	n=${B}/src/nftables-${PV}/src/nft
	# a libtool wrapper script when the real binary is in .libs/
	head -c 4 $n | grep -q ELF || n=${B}/src/nftables-${PV}/src/.libs/nft
	echo $n
}

# Stripped as the bundle carries it; the oqvr-ssh recipe takes it from the sysroot.
do_install() {
	install -d ${D}${datadir}/oqvr-ssh-bin
	${STRIP} -o ${D}${datadir}/oqvr-ssh-bin/nft $(nft_binary)
	chmod 0755 ${D}${datadir}/oqvr-ssh-bin/nft
}

do_install:class-native() {
	install -D -m 0755 $(nft_binary) ${D}${bindir}/oqvr-nft
}

FILES:${PN} = "${datadir}/oqvr-ssh-bin"
INHIBIT_PACKAGE_STRIP = "1"
INHIBIT_PACKAGE_DEBUG_SPLIT = "1"
INHIBIT_SYSROOT_STRIP = "1"
INSANE_SKIP:${PN} += "already-stripped"

BBCLASSEXTEND = "native"
