# SPDX-License-Identifier: GPL-3.0-or-later
SUMMARY = "The Quest 2 (hollywood) mainline kernel: Image, DTB and modules tarball"
DESCRIPTION = "Linux 6.18.55 from kernel.org with kernel/patches/series and one of two tails applied \
(kernel/patches-debug/series, the kernel tested on the device, or kernel/patches-release/series), configured as kernel/build.sh does (defconfig plus the quest2 fragments) \
and built with the distro's cross compiler. Deploys Image, the hollywood \
DTB, the .config and modules-quest2.tar.gz: the modules_install tree (modules stripped as kernel/build.sh strips \
them) with an empty firmware/ directory, in the tar layout the headset's modules tarballs use."
HOMEPAGE = "https://www.kernel.org"
LICENSE = "GPL-2.0-only"
LIC_FILES_CHKSUM = "file://COPYING;md5=6bc538ed5bd9a7fc9398086aedcd7e46"

SRC_URI = "https://cdn.kernel.org/pub/linux/kernel/v6.x/linux-${PV}.tar.xz"
SRC_URI[sha256sum] = "f410638061a165c12f42ab871d2f3fcd525515359b5faeee80969cff84524df9"

# The series in order, then whatever a local layer adds (OQVR_KERNEL_PATCHES, files on its FILESEXTRAPATHS), then
# the tail: with OQVR_KERNEL_DEBUG = "1" the debug series, with "0" the release one. They are applied with patch: the
# tree stays a plain tarball tree, so the release string carries no commit hash of this build's own making.
OQVR_KERNEL_DEBUG ?= "1"
OQVR_KERNEL_PATCHES ?= ""
FILESEXTRAPATHS:prepend := "${OQVR_TOP}/kernel/patches:${OQVR_TOP}/kernel/patches-debug:${OQVR_TOP}/kernel/patches-release:"
OQVR_SERIES_DIRS = "kernel/patches kernel/patches-debug kernel/patches-release"
inherit oqvr-series
OQVR_KERNEL_SERIES := "${@oqvr_series(d, 'kernel/patches')}"
OQVR_KERNEL_DEBUG_SERIES := "${@oqvr_series(d, 'kernel/patches-debug')}"
OQVR_KERNEL_RELEASE_SERIES := "${@oqvr_series(d, 'kernel/patches-release')}"
OQVR_KERNEL_TAIL = "${@'DEBUG' if d.getVar('OQVR_KERNEL_DEBUG') == '1' else 'RELEASE'}"
SRC_URI += "${@' '.join('file://' + p for p in d.getVar('OQVR_KERNEL_SERIES').split())}"
SRC_URI += "${@' '.join('file://' + p for p in d.getVar('OQVR_KERNEL_PATCHES').split())}"
SRC_URI += "${@' '.join('file://' + p for p in d.getVar('OQVR_KERNEL_%s_SERIES' % d.getVar('OQVR_KERNEL_TAIL')).split())}"
PATCHTOOL = "patch"

inherit kernel
# After the class (which sets S to the shared kernel-source): the tarball's top directory, moved there by
# do_symlink_kernsrc.
S = "${UNPACKDIR}/linux-${PV}"

COMPATIBLE_MACHINE = "quest2"
KERNEL_IMAGETYPE = "Image"
KERNEL_DEVICETREE = "qcom/sm8250-oculus-hollywood.dtb qcom/sm8250-oculus-hollywood-cold.dtb \
    qcom/sm8250-oculus-hollywood-cold-shell.dtb"
# The release string: 6.18.55 plus this (a local layer sets the one its build is pinned under).
KERNEL_LOCALVERSION ?= ""
# Every build timestamp is the release epoch, as kernel/build.sh's callers set it (Thu Jan 1 00:00:00 UTC 2026).
SOURCE_DATE_EPOCH = "1767225600"
# No initramfs bundled, no kernel packages in the image: the headset takes the deployed files.
INITRAMFS_IMAGE = ""
KERNEL_PACKAGE_NAME = "kernel"

# The configuration is arm64's defconfig plus these fragments of the series, as in kernel/build.sh, and nothing else: a
# file://defconfig is not read. A local layer that needs another option appends its fragment, a file in the tree's
# arch/arm64/configs/.
OQVR_KERNEL_TAIL_FRAGMENT = "${@'quest2-diag.config' if d.getVar('OQVR_KERNEL_TAIL') == 'DEBUG' else 'quest2-release.config'}"
OQVR_KERNEL_FRAGMENTS = "quest2.config ${OQVR_KERNEL_TAIL_FRAGMENT} \
    quest2-iter.config quest2-gpu.config quest2-smmu.config quest2-audio.config quest2-bt.config"
do_configure:prepend() {
	# Made anew each time: a .config left by an earlier run would hide a change of the list above.
	oe_runmake -C ${S} O=${B} defconfig ${OQVR_KERNEL_FRAGMENTS}
}
# After every step of do_configure, a local layer's too: no kernel without the options that keep the headset safe.
oqvr_config_check() {
	sh ${OQVR_TOP}/kernel/check-config.sh ${@d.getVar('OQVR_KERNEL_TAIL').lower()} ${B}/.config
}
do_configure[postfuncs] += "oqvr_config_check"
do_configure[file-checksums] += "${OQVR_TOP}/kernel/check-config.sh:True ${OQVR_TOP}/kernel/config-required.txt:True"

DTB_NAME = "sm8250-oculus-hollywood.dtb"
# For a start from the boot loader (kernel/cold/)
COLD_DTB_NAMES = "sm8250-oculus-hollywood-cold.dtb sm8250-oculus-hollywood-cold-shell.dtb"
do_deploy:append() {
	o=${DEPLOYDIR}/linux-oqvr
	install -d $o
	install -m 0644 ${B}/arch/arm64/boot/Image $o/Image
	for d in ${DTB_NAME} ${COLD_DTB_NAMES}; do
		install -m 0644 ${B}/arch/arm64/boot/dts/qcom/$d $o/$d
	done
	install -m 0644 ${B}/.config $o/config
	install -m 0644 ${B}/System.map $o/System.map
	rel=$(cat ${B}/include/config/kernel.release)
	echo $rel > $o/kernel.release
	r=${B}/oqvr-modtar
	rm -rf $r
	oe_runmake -C ${B} INSTALL_MOD_PATH=$r INSTALL_MOD_STRIP=1 modules_install
	rm -f $r/lib/modules/$rel/build $r/lib/modules/$rel/source
	install -d -m 0775 $r/lib/modules/$rel/firmware
	tar -C $r --sort=name --owner=0 --group=0 --numeric-owner --mtime=@${SOURCE_DATE_EPOCH} -cf - lib \
		| gzip -n -9 > $o/modules-quest2.tar.gz
	rm -rf $r
	(cd $o && sha256sum Image ${DTB_NAME} ${COLD_DTB_NAMES} config modules-quest2.tar.gz > SHA256SUMS)
}
# The series are this project's own, kept as git format-patch files; they carry no Upstream-Status tag.
ERROR_QA:remove = "patch-status"
WARN_QA:remove = "patch-status"
