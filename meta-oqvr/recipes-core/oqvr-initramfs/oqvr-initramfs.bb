# SPDX-License-Identifier: GPL-3.0-or-later
SUMMARY = "Stage 1's initramfs: the init, the static BusyBox, the bring-up plan and its boot modules"
DESCRIPTION = "initramfs/build.py over the musl static BusyBox (oqvr-initramfs-tools, mc:musl), the bring-up \
plan pinned to this build (initramfs/plan_repin.py: the release line and each module's sha256 from linux-oqvr's \
modules tarball) and the plan's boot modules. No firmware: the GPU reads its own at run time. Deploys \
mainline-init.cpio.gz and the plan it carries."
LICENSE = "GPL-2.0-only & GPL-3.0-or-later"
LIC_FILES_CHKSUM = "file://build.py;beginline=2;endline=2;md5=829e563511c9a1d6d41f17a7a4989d6a"

FILESEXTRAPATHS:prepend := "${OQVR_TOP}:"
SRC_URI = "file://initramfs;subdir=oqvr"
S = "${UNPACKDIR}/oqvr/initramfs"

inherit python3native deploy nopackages
DEPENDS = "python3-native"
INHIBIT_DEFAULT_DEPS = "1"
OQVR_MUSL_DEPLOY = "${TOPDIR}/tmp-musl/deploy/images/${MACHINE}/oqvr-initramfs-tools"
do_compile[mcdepends] = "mc::musl:oqvr-initramfs-tools:do_deploy"
do_compile[depends] += "virtual/kernel:do_deploy"

do_compile() {
	t=${OQVR_MUSL_DEPLOY}
	k=${DEPLOY_DIR_IMAGE}/linux-oqvr
	rm -rf ${B}/out
	install -d ${B}/out
	python3 ${S}/plan_repin.py ${S}/bringup.plan $k/modules-quest2.tar.gz ${B}/out/bringup.plan
	python3 ${S}/build.py --busybox $t/busybox --parts $t/oqvr-parts \
		--bringup-plan ${B}/out/bringup.plan --boot-modules $k/modules-quest2.tar.gz \
		--output ${B}/out/mainline-init.cpio.gz > ${B}/out/build.log
	cat ${B}/out/build.log
}
do_install[noexec] = "1"

do_deploy() {
	install -d ${DEPLOYDIR}/oqvr-initramfs
	install -m 0644 ${B}/out/mainline-init.cpio.gz ${B}/out/bringup.plan ${B}/out/build.log ${DEPLOYDIR}/oqvr-initramfs/
	install -m 0644 ${OQVR_MUSL_DEPLOY}/build-info.txt ${DEPLOYDIR}/oqvr-initramfs/tools-build-info.txt
}
addtask deploy after do_compile before do_build
PACKAGES = ""
