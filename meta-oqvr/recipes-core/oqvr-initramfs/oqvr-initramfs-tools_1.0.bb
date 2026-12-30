# SPDX-License-Identifier: GPL-3.0-or-later
SUMMARY = "The initramfs's static programs: BusyBox and oqvr-parts (musl)"
DESCRIPTION = "BusyBox 1.36.1 (defconfig plus initramfs/busybox.config.fragment), static, stripped, with the \
applet set of initramfs/busybox-applets.txt; and oqvr-parts (initramfs/parts), which reads Android's partitions. Built in the musl multiconfig (mc:musl)."
HOMEPAGE = "https://busybox.net"
LICENSE = "GPL-2.0-only & GPL-3.0-or-later"
LIC_FILES_CHKSUM = "file://busybox-1.36.1/LICENSE;md5=de10de48642ab74318e893a61105afbb \
    file://${COMMON_LICENSE_DIR}/GPL-3.0-or-later;md5=1c76c4cc354acaac30ed4d5eefea7245"

SRC_URI = "https://busybox.net/downloads/busybox-1.36.1.tar.bz2;name=busybox \
    file://busybox.config.fragment file://busybox-applets.txt file://parts \
"
SRC_URI[busybox.sha256sum] = "b8cc24c9574d809e7279c3be349795c5d5ceb6fdf19ca709f80cde50e47de314"
FILESEXTRAPATHS:prepend := "${OQVR_TOP}/initramfs:"
S = "${UNPACKDIR}"

inherit deploy
COMPATIBLE_HOST:libc-glibc = "null"

export KCONFIG_NOTIMESTAMP = "1"
do_compile() {
	o=${B}/out
	rm -rf $o
	install -d $o
	# BusyBox: defconfig, then the fragment's overrides (each line replaces its key), then oldconfig.
	bb="make -C ${S}/busybox-1.36.1 O=${B}/busybox CROSS_COMPILE=${TARGET_PREFIX} CC='${CC}' LD='${CCLD}' \
		HOSTCC='${BUILD_CC}' HOSTCFLAGS='${BUILD_CFLAGS}' HOSTLDFLAGS='${BUILD_LDFLAGS}' SKIP_STRIP=y V=1"
	rm -rf ${B}/busybox
	install -d ${B}/busybox
	eval $bb defconfig
	while IFS= read -r line; do
		case $line in ''|'#'*) continue ;; esac
		key=${line%%=*}
		sed -i -e "/^$key=/d" -e "/^# $key is not set/d" ${B}/busybox/.config
		case $line in
		*=n) echo "# $key is not set" >> ${B}/busybox/.config ;;
		*) echo "$line" >> ${B}/busybox/.config ;;
		esac
	done < ${S}/busybox.config.fragment
	yes "" | eval $bb oldconfig >/dev/null
	eval $bb -j ${@oe.utils.parallel_make(d)} busybox busybox.links
	install -m 0755 ${B}/busybox/busybox $o/busybox
	${STRIP} -s $o/busybox
	install -m 0644 ${B}/busybox/.config $o/busybox.config
	# The applet set must be busybox-applets.txt's (the archive's links are made from that list).
	sed 's|.*/||' ${B}/busybox/busybox.links | LC_ALL=C sort > $o/busybox.applets
	LC_ALL=C sort ${S}/busybox-applets.txt | cmp -s - $o/busybox.applets || {
		LC_ALL=C sort ${S}/busybox-applets.txt | diff - $o/busybox.applets | head -n 20
		bbfatal "busybox: the applet set differs from initramfs/busybox-applets.txt"
	}

	CC="${CC}" CFLAGS="${CFLAGS} ${LDFLAGS}" sh ${S}/parts/build.sh $o/oqvr-parts
	${STRIP} -s $o/oqvr-parts
	for p in busybox oqvr-parts; do
		${READELF} -l $o/$p | grep -q INTERP && bbfatal "$p is not static"
	done
	{
		echo "musl $(${CC} -dumpmachine); gcc $(${CC} -dumpversion)"
		echo "busybox 1.36.1"
		(cd $o && sha256sum busybox oqvr-parts)
	} > $o/build-info.txt
}
do_install[noexec] = "1"

do_deploy() {
	install -d ${DEPLOYDIR}/oqvr-initramfs-tools
	cp ${B}/out/* ${DEPLOYDIR}/oqvr-initramfs-tools/
}
addtask deploy after do_compile before do_build
inherit nopackages
PACKAGES = ""
