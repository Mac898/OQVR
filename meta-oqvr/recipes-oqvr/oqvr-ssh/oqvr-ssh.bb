# SPDX-License-Identifier: GPL-3.0-or-later
SUMMARY = "The headset's SSH bundle (oqvr-ssh.tar.xz): dropbear, nft, the oqvr-ssh script and the wlan0 filter"
DESCRIPTION = "Assembles oqvr-ssh.tar.xz with userspace/ssh/bundle.py from the static dropbear and nft of \
oqvr-dropbear and oqvr-nft, and installs the same tree at /opt/oqvr/ssh. The rule set's listing comes from the \
native nft of the same source, loaded in a private user and network namespace of the build task."
HOMEPAGE = "https://github.com/Mac898/OQVR"
LICENSE = "GPL-3.0-or-later & MIT & BSD-3-Clause & BSD-2-Clause & WTFPL & Unlicense & GPL-2.0-only & LGPL-2.1-or-later"
LIC_FILES_CHKSUM = "file://bundle.py;beginline=2;endline=2;md5=eb6d9f9bdbcd341cc34277a457d9862d"

FILESEXTRAPATHS:prepend := "${OQVR_TOP}/userspace/ssh:"
SRC_URI = "file://bundle.py file://oqvr-ssh file://wlan0-in.nft.in file://localoptions.h file://SOURCES"
S = "${UNPACKDIR}"
B = "${WORKDIR}/build"
DEPENDS = "oqvr-dropbear oqvr-nft oqvr-nft-native"
RDEPENDS:${PN} = "${VIRTUAL-RUNTIME_base-utils}"

inherit oqvr-deploy

# Who may open new SSH connections over wlan0: `lease` (the release's: wlan0's own leased subnet, filled in at run
# time by `oqvr-ssh up`) or a fixed A.B.C.D/N, set from a local configuration layer.
OQVR_SSH_HOST_NET ?= "lease"

do_configure[noexec] = "1"

do_compile() {
	rm -rf ${B}/bin ${B}/listing-work*
	install -d ${B}/bin
	for x in dropbear dropbearkey nft; do
		install -m 0755 ${STAGING_DATADIR}/oqvr-ssh-bin/$x ${B}/bin/$x
	done
	glibc=$(printf '#include <features.h>\n__GLIBC__.__GLIBC_MINOR__\n' | ${CPP} -P - | tr -d ' ' | tail -n 1)
	{
		echo "arch ${TARGET_ARCH}"
		echo "build meta-oqvr (${DISTRO} ${DISTRO_VERSION}, ${TARGET_SYS})"
		echo "gcc $(${CC} -dumpversion); glibc $glibc (static)"
		grep -v '^#' ${S}/SOURCES | awk 'NF {print "source " $2 " " $1}'
		echo "localoptions.h $(sha256sum ${S}/localoptions.h | cut -d' ' -f1)"
		echo "version Dropbear v$(sed -n 's/.* dropbear-\(.*\)\.tar\.bz2 .*/\1/p' ${S}/SOURCES) (source tarball)"
		echo "version nftables $(sed -n 's/.* nftables-\(.*\)\.tar\.xz .*/\1/p' ${S}/SOURCES) (source tarball)"
		(cd ${B}/bin && sha256sum dropbear dropbearkey nft)
	} > ${B}/bin/BUILD-INFO.txt
	python3 -I ${S}/bundle.py --bin ${B}/bin --host-net ${OQVR_SSH_HOST_NET} \
		--nft ${STAGING_BINDIR_NATIVE}/oqvr-nft --out ${B}
}
do_compile[vardeps] += "OQVR_SSH_HOST_NET"

do_install() {
	install -d ${D}/opt/oqvr
	tar -xJf ${B}/oqvr-ssh.tar.xz -C ${D}/opt/oqvr --no-same-owner
}

FILES:${PN} = "/opt/oqvr/ssh"
# The binaries are stripped already: the image carries the bundle's bytes.
INHIBIT_PACKAGE_STRIP = "1"
INHIBIT_PACKAGE_DEBUG_SPLIT = "1"
INSANE_SKIP:${PN} += "already-stripped"
OQVR_DEPLOY_FILES = "oqvr-ssh.tar.xz"
