# SPDX-License-Identifier: GPL-3.0-or-later
SUMMARY = "A minimal FFmpeg 7.1 for the streaming client's software decoder fallback"
DESCRIPTION = "FFmpeg for the WiVRn client: libavcodec (H.264 and HEVC software decoders and \
parsers only), libavutil and libswscale, shared, no external libraries, no programs. The release the client is \
built against today (oe-core has 8.0): same sonames. Installed under its own prefix in the sysroot only."
HOMEPAGE = "https://ffmpeg.org"
LICENSE = "LGPL-2.1-or-later"
LIC_FILES_CHKSUM = "file://COPYING.LGPLv2.1;md5=bd7a443320af8c812e4c18d1b79df004 \
                    file://LICENSE.md;md5=d62f7dc46e5dd02bf89ab1aac8c51bba"

SRC_URI = "https://ffmpeg.org/releases/ffmpeg-${PV}.tar.xz"
SRC_URI[sha256sum] = "089bc60fb59d6aecc5d994ff530fd0dcb3ee39aa55867849a2bbc4e555f9c304"
S = "${UNPACKDIR}/ffmpeg-${PV}"

inherit pkgconfig

OQVR_FFMPEG_PREFIX = "${libdir}/oqvr-ffmpeg"

do_configure() {
	cd ${B}
	p=${OQVR_FFMPEG_PREFIX}
	${S}/configure --prefix=$p --libdir=$p/lib --shlibdir=$p/lib --incdir=$p/include --datadir=$p/share \
		--enable-cross-compile --arch=aarch64 --target-os=linux \
		--cc="${CC}" --cxx="${CXX}" --ld="${CC}" --ar="${AR}" --nm="${NM}" --ranlib="${RANLIB}" \
		--strip="${STRIP}" --pkg-config=pkg-config --extra-cflags="${CFLAGS}" --extra-ldflags="${LDFLAGS}" \
		--disable-everything --disable-autodetect --disable-programs --disable-doc --disable-avdevice \
		--disable-avformat --disable-avfilter --disable-swresample --disable-network --enable-shared \
		--disable-static --enable-pic --enable-decoder=h264,hevc --enable-parser=h264,hevc \
		--disable-stripping
	# avutil_configuration() and its siblings return the configure line, which names the compiler and sysroot
	# under TMPDIR: those paths become <TMPDIR>, so no library names the build machine.
	grep -q '^#define FFMPEG_CONFIGURATION ' ${B}/config.h || bbfatal "no FFMPEG_CONFIGURATION in config.h"
	sed -i "/^#define FFMPEG_CONFIGURATION /s#${TMPDIR}#<TMPDIR>#g" ${B}/config.h
}
do_compile() {
	oe_runmake -C ${B}
}
do_install() {
	oe_runmake -C ${B} install DESTDIR=${D}
	# The API examples land in the distro's datadir; nothing uses them.
	rm -rf ${D}${OQVR_FFMPEG_PREFIX}/share ${D}${datadir}
}

PACKAGES = "${PN}-dbg ${PN}"
FILES:${PN}-dbg += "${OQVR_FFMPEG_PREFIX}/lib/.debug"
FILES:${PN} = "${OQVR_FFMPEG_PREFIX}"
SYSROOT_DIRS += "${OQVR_FFMPEG_PREFIX}"
INSANE_SKIP:${PN} += "dev-so libdir staticdev"
