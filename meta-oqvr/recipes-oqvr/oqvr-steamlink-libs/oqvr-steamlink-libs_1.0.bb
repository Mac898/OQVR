# SPDX-License-Identifier: GPL-3.0-or-later
SUMMARY = "Library names a user's arm64 Steam Link client opens at run time that the image has under another name"
DESCRIPTION = "The Steam Link client opens OpenSSL's libcrypto by its unversioned development name (libcrypto.so), \
which only openssl-dev installs in ${libdir} (with the headers). This package links that name to the image's own \
libcrypto in a directory of its own, ${OQVR_STEAMLINK_LIBDIR}, so that only a program started with it on \
LD_LIBRARY_PATH finds it there and nothing else in the image changes."
LICENSE = "GPL-3.0-or-later"
LIC_FILES_CHKSUM = "file://${COMMON_LICENSE_DIR}/GPL-3.0-or-later;md5=1c76c4cc354acaac30ed4d5eefea7245"

# Only for the sysroot's libcrypto.so, which names the soname the link points to.
DEPENDS = "openssl"
S = "${UNPACKDIR}"

OQVR_STEAMLINK_LIBDIR = "${libdir}/oqvr/steamlink/lib"

do_configure[noexec] = "1"
do_compile[noexec] = "1"

do_install() {
	soname=$(readlink ${STAGING_LIBDIR}/libcrypto.so)
	case "$soname" in
	libcrypto.so.[0-9]*) ;;
	*) bbfatal "the sysroot's libcrypto.so does not point to a versioned libcrypto (got '$soname')" ;;
	esac
	[ -e ${STAGING_LIBDIR}/$soname ] || bbfatal "$soname is not in the sysroot"
	install -d ${D}${OQVR_STEAMLINK_LIBDIR}
	ln -sr ${D}${libdir}/$soname ${D}${OQVR_STEAMLINK_LIBDIR}/libcrypto.so
}

FILES:${PN} = "${OQVR_STEAMLINK_LIBDIR}"
RDEPENDS:${PN} = "libcrypto"
# The point of the package is an unversioned .so name outside a -dev package.
INSANE_SKIP:${PN} = "dev-so"
