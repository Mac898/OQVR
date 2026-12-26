# SPDX-License-Identifier: GPL-3.0-or-later
SUMMARY = "The kexec loader map: quest_kexec.ko and its helpers for every Android kernel group"
DESCRIPTION = "Runs loader/build.sh: per group of loader/groups.json, Meta's published Quest 2 kernel source at \
the group's build_commit, configured and prepared, then the loader and its two helper modules built against \
exactly that group's CRCs with clang and ld.lld (the distro's). Deploys the map the app takes as \
LOADER_BUILD_MAP: loaders.json, <group>/*.ko, SHA256SUMS, BUILD-INFO.txt."
HOMEPAGE = "https://github.com/Mac898/quest-kexec"
LICENSE = "GPL-2.0-only"
LIC_FILES_CHKSUM = "file://loader/LICENSE;md5=${@bb.utils.md5_file(os.path.join(d.getVar('OQVR_TOP'), 'loader/LICENSE'))}"

# One bare clone of the published kernel source at its newest group commit: every group's build_commit is an
# ancestor of it, so build.sh checks each out from this clone.
SRC_URI = "git://github.com/facebookincubator/oculus-linux-kernel.git;protocol=https;branch=oculus-quest2-kernel-master;bareclone=1;destsuffix=kernel.git;name=kernel \
    file://loader;subdir=oqvr \
"
SRCREV_kernel = "6db4a0bd52d8a090896dda99d78df2dc39f500fd"
FILESEXTRAPATHS:prepend := "${OQVR_TOP}:"
S = "${UNPACKDIR}/oqvr"
# Its own build directory: do_compile cleans B, which must not be the source.
B = "${WORKDIR}/build"
PV = "1.0"

DEPENDS = "virtual/cross-binutils clang-native lld-native llvm-native kmod-native bc-native bison-native flex-native openssl-native \
    python3-native"
INHIBIT_DEFAULT_DEPS = "0"
inherit python3native deploy nopackages

# build.sh calls the GNU binutils by their usual triplet; the distro's cross binutils serve.
do_compile() {
	t=${WORKDIR}/oqvr-bin
	rm -rf $t
	install -d $t
	for b in as ld objcopy objdump nm ar strip readelf; do
		p=$(command -v ${TARGET_PREFIX}$b) || bbfatal "no ${TARGET_PREFIX}$b"
		ln -s $p $t/aarch64-linux-gnu-$b
	done
	export PATH=$t:$PATH
	# build.sh's HOSTCC is clang: the kernel's host tools find the native sysroot's OpenSSL this way.
	export CPATH=${STAGING_INCDIR_NATIVE} LIBRARY_PATH=${STAGING_LIBDIR_NATIVE} LD_LIBRARY_PATH=${STAGING_LIBDIR_NATIVE}
	rm -rf ${B}/map ${B}/work
	sh ${S}/loader/build.sh --out ${B}/map --work ${B}/work --kernel-git ${UNPACKDIR}/kernel.git \
		--jobs ${@oe.utils.parallel_make(d)}
}
do_compile[cleandirs] = "${B}"
do_install[noexec] = "1"

do_deploy() {
	install -d ${DEPLOYDIR}/oqvr-loader
	cp -R --no-preserve=ownership ${B}/map/. ${DEPLOYDIR}/oqvr-loader/
	find ${DEPLOYDIR}/oqvr-loader -name build.log -delete
}
addtask deploy after do_compile before do_build
PACKAGES = ""
