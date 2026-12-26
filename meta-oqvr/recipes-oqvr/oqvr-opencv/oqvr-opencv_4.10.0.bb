# SPDX-License-Identifier: GPL-3.0-or-later
SUMMARY = "OpenCV 4.10, shared, the module set Basalt and Monado's SLAM tracker use"
DESCRIPTION = "OpenCV for the SLAM tracker: shared libraries, core imgproc imgcodecs highgui video calib3d \
features2d flann, no third-party codecs but PNG (bundled; zlib is the system's). The release built for the SLAM \
add-on today (meta-oe has 4.13): same version, same tracking. Installed under its own prefix: the libraries in the \
package, which the image carries once for Basalt, Monado and the bundles that hold them."
HOMEPAGE = "https://opencv.org"
LICENSE = "Apache-2.0"
LIC_FILES_CHKSUM = "file://LICENSE;md5=3b83ef96387f14655fc854ddc3c6bd57"

SRC_URI = "https://github.com/opencv/opencv/archive/refs/tags/${PV}.tar.gz;downloadfilename=opencv-${PV}.tar.gz"
SRC_URI[sha256sum] = "b2171af5be6b26f7a06b1229948bbb2bdaa74fcf5cd097e0af6378fce50a6eb9"
# GitHub release archives, checked by sha256 (the ones the upstream build pins).
INSANE_SKIP += "src-uri-bad"
S = "${UNPACKDIR}/opencv-${PV}"

DEPENDS = "zlib"
inherit cmake

OQVR_OPENCV_PREFIX = "${libdir}/oqvr-opencv"
EXTRA_OECMAKE = "-DCMAKE_INSTALL_PREFIX=${OQVR_OPENCV_PREFIX} \
    -DBUILD_LIST=core,imgproc,imgcodecs,highgui,video,calib3d,features2d,flann \
    -DBUILD_SHARED_LIBS=ON -DBUILD_TESTS=OFF -DBUILD_PERF_TESTS=OFF -DBUILD_EXAMPLES=OFF -DBUILD_opencv_apps=OFF \
    -DBUILD_JAVA=OFF -DBUILD_opencv_python3=OFF -DBUILD_opencv_python2=OFF -DBUILD_DOCS=OFF \
    -DWITH_GTK=OFF -DWITH_QT=OFF -DWITH_OPENGL=OFF -DWITH_FFMPEG=OFF -DWITH_GSTREAMER=OFF -DWITH_V4L=OFF \
    -DWITH_1394=OFF -DWITH_TBB=OFF -DWITH_OPENMP=OFF -DWITH_IPP=OFF -DWITH_ITT=OFF -DWITH_OPENCL=OFF -DWITH_EIGEN=OFF \
    -DWITH_LAPACK=OFF -DWITH_PROTOBUF=OFF -DWITH_JPEG=OFF -DWITH_TIFF=OFF -DWITH_WEBP=OFF -DWITH_OPENJPEG=OFF \
    -DWITH_JASPER=OFF -DWITH_OPENEXR=OFF -DWITH_AVIF=OFF -DWITH_IMGCODEC_HDR=OFF -DWITH_IMGCODEC_SUNRASTER=OFF \
    -DWITH_IMGCODEC_PFM=OFF -DWITH_PNG=ON -DBUILD_PNG=ON -DBUILD_ZLIB=OFF -DWITH_ADE=OFF -DWITH_VA=OFF \
    -DWITH_VA_INTEL=OFF -DWITH_WAYLAND=OFF -DWITH_GTK_2_X=OFF -DWITH_FREETYPE=OFF -DWITH_OBSENSOR=OFF \
    -DWITH_CAROTENE=OFF -DWITH_KLEIDICV=OFF -DCV_TRACE=OFF -DOPENCV_GENERATE_PKGCONFIG=OFF \
    -DOPENCV_ENABLE_NONFREE=OFF -DCMAKE_SKIP_INSTALL_RPATH=ON"

PACKAGES = "${PN}-dbg ${PN} ${PN}-dev"
# The prefix is ${libdir}/${BPN}, which the default FILES:${PN} would take: the package has the versioned libraries,
# -dev the headers, the CMake package and the link names (sysroot only, never in an image).
FILES:${PN} = "${OQVR_OPENCV_PREFIX}/lib/lib*.so.*"
FILES:${PN}-dev = "${OQVR_OPENCV_PREFIX}"
SYSROOT_DIRS += "${OQVR_OPENCV_PREFIX}"
# -dev's CMake package and -src's sources as unpacked name the build directories.
INSANE_SKIP:${PN}-dev += "buildpaths"
INSANE_SKIP:${PN}-src += "buildpaths"
# The build information string (compiler path, --sysroot) and the build directory OpenCV compiles into every
# program that links it: the paths under TMPDIR become <TMPDIR>, so no binary names the build machine.
do_configure:append() {
	for f in ${B}/modules/core/version_string.inc ${B}/opencv_data_config.hpp; do
		[ -f $f ] || bbfatal "OpenCV did not generate $f"
		sed -i "s#${TMPDIR}#<TMPDIR>#g" $f
	done
}
do_install:append() {
	rm -rf ${D}${OQVR_OPENCV_PREFIX}/bin
	ls ${D}${OQVR_OPENCV_PREFIX}/lib/libopencv_core.so.* > /dev/null || bbfatal "OpenCV installed no shared libopencv_core"
	[ -z "$(find ${D}${OQVR_OPENCV_PREFIX} -name '*.a')" ] || bbfatal "OpenCV installed static archives in a shared build"
	# No run path in the installed libraries: the bundles and the image find them by their own directories.
	for f in ${D}${OQVR_OPENCV_PREFIX}/lib/lib*.so.*; do
		[ -L $f ] && continue
		! ${READELF} -d $f | grep -qE '\((RPATH|RUNPATH)\)' || bbfatal "OpenCV installed $f with a run path"
	done
}
