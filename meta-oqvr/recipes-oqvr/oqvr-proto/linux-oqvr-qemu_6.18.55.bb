# SPDX-License-Identifier: GPL-3.0-or-later
SUMMARY = "Init split prototype (qemu): a small kernel for qemu's virt machine from the same 6.18.55 tarball"
DESCRIPTION = "allnoconfig plus qemu-virt.config: virtio disk, PL011 console, softdog, what systemd needs. Not a \
headset kernel: it carries none of the series."
HOMEPAGE = "https://www.kernel.org"
LICENSE = "GPL-2.0-only"
LIC_FILES_CHKSUM = "file://COPYING;md5=6bc538ed5bd9a7fc9398086aedcd7e46"
SRC_URI = "https://cdn.kernel.org/pub/linux/kernel/v6.x/linux-${PV}.tar.xz file://qemu-virt.config"
SRC_URI[sha256sum] = "f410638061a165c12f42ab871d2f3fcd525515359b5faeee80969cff84524df9"
S = "${UNPACKDIR}/linux-${PV}"
SOURCE_DATE_EPOCH = "1767225600"
inherit kernel-arch deploy nopackages pkgconfig
DEPENDS += "bc-native bison-native flex-native openssl-native elfutils-native"
EXTRA_OEMAKE = "-C ${S} O=${B} ARCH=${ARCH} CROSS_COMPILE=${TARGET_PREFIX} CC='${KERNEL_CC}' LD='${KERNEL_LD}' \
    AR='${KERNEL_AR}' OBJCOPY='${KERNEL_OBJCOPY}' HOSTCC='${BUILD_CC}' HOSTCFLAGS='${BUILD_CFLAGS}' \
    HOSTLDFLAGS='${BUILD_LDFLAGS}' KBUILD_BUILD_USER=oe-user KBUILD_BUILD_HOST=oe-host \
    KBUILD_BUILD_TIMESTAMP='Thu Jan  1 00:00:00 UTC 2026'"
do_configure() {
	oe_runmake allnoconfig KCONFIG_ALLCONFIG=${UNPACKDIR}/qemu-virt.config
	# Every line of the fragment must have stuck.
	grep '^CONFIG_.*=y' ${UNPACKDIR}/qemu-virt.config | while read l; do
		grep -qx "$l" ${B}/.config || bbfatal "qemu-virt.config: $l did not stick"
	done
}
do_compile() {
	oe_runmake Image
}
do_install[noexec] = "1"
do_deploy() {
	install -d ${DEPLOYDIR}/oqvr-proto
	install -m 0644 ${B}/arch/arm64/boot/Image ${DEPLOYDIR}/oqvr-proto/Image-virt
	install -m 0644 ${B}/.config ${DEPLOYDIR}/oqvr-proto/config-virt
}
addtask deploy after do_compile before do_build
COMPATIBLE_MACHINE = "quest2"
PACKAGES = ""
