# SPDX-License-Identifier: GPL-3.0-or-later
SUMMARY = "llvm-mingw: Clang, LLD and the mingw-w64 runtime for Windows on ARM64, bs-arm64's PE compiler"
DESCRIPTION = "The llvm-mingw release bs-arm64 builds with (its versions.env LLVM_MINGW_VERSION), the upstream \
prebuilt toolchain for the build host (UCRT, Ubuntu 22.04 build: x86_64 or aarch64 hosts), as bs-arm64's own build.sh \
downloads it: Clang and LLD, the mingw-w64 headers and CRT, compiler-rt and libc++. bs-arm64 compiles its DLLs and \
DXVK with it. A native tool: nothing of it reaches an image except the runtime parts the PE files link statically."
HOMEPAGE = "https://github.com/mstorsjo/llvm-mingw"
# llvm-mingw's scripts are ISC; LLVM (Clang, LLD, compiler-rt, libc++) is Apache-2.0 WITH LLVM-exception; mingw-w64's
# headers and CRT are ZPL-2.1 and public domain, with parts under other permissive licences.
LICENSE = "ISC & Apache-2.0-with-LLVM-exception & ZPL-2.1"
LIC_FILES_CHKSUM = "file://LICENSE.TXT;md5=8a15a0759ef07f2682d2ba4b893c9afe"

LLVM_MINGW_HOST = "${BUILD_ARCH}"
SRC_URI = "https://github.com/mstorsjo/llvm-mingw/releases/download/${PV}/llvm-mingw-${PV}-ucrt-ubuntu-22.04-${LLVM_MINGW_HOST}.tar.xz;name=${LLVM_MINGW_HOST}"
SRC_URI[x86_64.sha256sum] = "bb7bb7654b33d5aa8712acb837c963b2e0c56352560c76105270a3268c665c21"
SRC_URI[aarch64.sha256sum] = "07d21263c56bfe9a713db6fdb3f7434bf4c121a005e40397d3b4c0170fb06769"
S = "${UNPACKDIR}/llvm-mingw-${PV}-ucrt-ubuntu-22.04-${LLVM_MINGW_HOST}"

inherit native

python () {
    if d.getVar('BUILD_ARCH') not in ('x86_64', 'aarch64'):
        raise bb.parse.SkipRecipe('llvm-mingw publishes host toolchains for x86_64 and aarch64 only')
}

do_configure[noexec] = "1"
do_compile[noexec] = "1"

# The toolchain is relocatable (its wrappers find themselves): one directory in the native sysroot. Consumers put
# ${STAGING_LIBDIR_NATIVE}/llvm-mingw/bin on PATH.
do_install() {
	[ -x ${S}/bin/aarch64-w64-mingw32-clang ] || bbfatal "llvm-mingw: no aarch64-w64-mingw32-clang"
	install -d ${D}${libdir}/llvm-mingw
	cp -a --no-preserve=ownership ${S}/. ${D}${libdir}/llvm-mingw/
}

# Prebuilt host binaries (linked against the host's glibc, as Ubuntu 22.04 builds them) and Windows runtime libraries:
# not for the native sysroot's checks.
INSANE_SKIP:${PN} += "arch already-stripped file-rdeps ldflags textrel"
