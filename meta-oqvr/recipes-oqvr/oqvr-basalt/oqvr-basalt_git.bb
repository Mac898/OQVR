# SPDX-License-Identifier: GPL-3.0-or-later
SUMMARY = "Basalt's VIT library (libbasalt.so) and the slam bundle for the headset's 6DoF head tracking"
DESCRIPTION = "The Monado fork of Basalt at SRCREV_basalt, with the submodules the library builds from (each at the \
commit Basalt's tree records), linked against OpenCV 4.10's shared libraries. Deploys slam.tar.xz: libbasalt.so, the \
TBB, fmt and OpenCV libraries it needs, Basalt's VIO settings and the config template."
HOMEPAGE = "https://gitlab.freedesktop.org/mateosss/basalt"
LICENSE = "BSD-3-Clause & Apache-2.0 & MIT"
LIC_FILES_CHKSUM = "file://LICENSE;md5=84b4a5f821e9b647868c61a8546f6734"

SRC_URI = "git://gitlab.freedesktop.org/mateosss/basalt.git;protocol=https;nobranch=1;name=basalt \
    git://gitlab.freedesktop.org/mateosss/basalt-headers.git;protocol=https;nobranch=1;name=headers;destsuffix=${BB_GIT_DEFAULT_DESTSUFFIX}/thirdparty/basalt-headers \
    git://github.com/laurentkneip/opengv.git;protocol=https;nobranch=1;name=opengv;destsuffix=${BB_GIT_DEFAULT_DESTSUFFIX}/thirdparty/opengv \
    git://github.com/CLIUtils/CLI11.git;protocol=https;nobranch=1;name=cli11;destsuffix=${BB_GIT_DEFAULT_DESTSUFFIX}/thirdparty/CLI11 \
    git://github.com/Neargye/magic_enum.git;protocol=https;nobranch=1;name=magicenum;destsuffix=${BB_GIT_DEFAULT_DESTSUFFIX}/thirdparty/magic_enum \
    git://github.com/strasdat/Sophus.git;protocol=https;nobranch=1;name=sophus;destsuffix=${BB_GIT_DEFAULT_DESTSUFFIX}/thirdparty/basalt-headers/thirdparty/Sophus \
    git://github.com/USCiLab/cereal.git;protocol=https;nobranch=1;name=cereal;destsuffix=${BB_GIT_DEFAULT_DESTSUFFIX}/thirdparty/basalt-headers/thirdparty/cereal \
    git://gitlab.com/libeigen/eigen.git;protocol=https;nobranch=1;name=eigen;destsuffix=${BB_GIT_DEFAULT_DESTSUFFIX}/thirdparty/basalt-headers/thirdparty/eigen \
    file://basalt-q2.toml.in \
    file://0001-vit-convert-8-bit-frames-row-by-row.patch \
    file://0002-keypoints-one-FAST-pass-per-cell.patch \
"
FILESEXTRAPATHS:prepend := "${OQVR_TOP}/userspace/slam:"
SRCREV_basalt = "df6e970c8da7636eb401a09e3317fbeaaf829b9a"
SRCREV_headers = "e6db0fb84c69614bc4923fde6c52154c221c1768"
SRCREV_opengv = "91f4b19c73450833a40e463ad3648aae80b3a7f3"
SRCREV_cli11 = "37bb6edc5317e99af72ef48405e65d9ca5218861"
SRCREV_magicenum = "e046b69a3736d314fad813e159b1c192eaef92cd"
SRCREV_sophus = "d0b7315a0d90fc6143defa54596a3a95d9fa10ec"
SRCREV_cereal = "ebef1e929807629befafbb2918ea1a08c7194554"
SRCREV_eigen = "bc3b39870ecb690a623a3f49149a358b95c5781d"
SRCREV_FORMAT = "basalt"
PV = "0+git"
S = "${UNPACKDIR}/${BB_GIT_DEFAULT_DESTSUFFIX}"

DEPENDS = "oqvr-opencv tbb fmt"
OQVR_SERIES_DIRS = "meta-oqvr/recipes-oqvr/oqvr-basalt/files"
inherit cmake oqvr-bundle oqvr-deploy oqvr-series

# The shared library only, float instantiations, no GUI or tests; tuned for the Kryo 585 (ARMv8.2-A with dotprod
# and fp16).
EXTRA_OECMAKE = "-DCMAKE_BUILD_TYPE=Release -DBASALT_BUILD_SHARED_LIBRARY_ONLY=ON -DBASALT_BUILD_VISUALIZATION=OFF \
    -DBASALT_ENABLE_ROSBAG2=OFF -DBASALT_INSTANTIATIONS_DOUBLE=OFF -DBASALT_INSTANTIATIONS_FLOAT=ON \
    -DBASALT_BUILD_TESTS=OFF -DSKIP_PERFORMANCE_COMPARISON=ON -DJUST_INSTALL_CEREAL=ON \
    -DCXX_MARCH=armv8.2-a+dotprod+fp16 -DCMAKE_CXX_COMPILER_LAUNCHER= -DCMAKE_C_COMPILER_LAUNCHER= \
    -DCMAKE_SHARED_LINKER_FLAGS='${LDFLAGS} -Wl,--gc-sections' \
    -DOpenCV_DIR=${STAGING_LIBDIR}/oqvr-opencv/lib/cmake/opencv4 -DCMAKE_SKIP_BUILD_RPATH=ON \
    -DCMAKE_DISABLE_FIND_PACKAGE_yaml-cpp=ON -DCMAKE_DISABLE_FIND_PACKAGE_SQLite3=ON \
    -DCMAKE_SKIP_INSTALL_RULES=ON"
# No install rules: do_install copies libbasalt.so itself, and CMake 4 refuses opengv's export (source-tree
# include paths, policy CMP0052 now always NEW). The bundle takes the build tree's library: no build run path (it
# would name OpenCV's directory in this build's sysroot).
OECMAKE_TARGET_COMPILE = "basalt"

OQVR_SLAM_LIBS = "libtbb.so.12 libfmt.so.12"
# Libraries the runtime bundle already carries; the slam bundle does not repeat them.
OQVR_SLAM_SHARED = "ld-linux-aarch64.so.1 libc.so.6 libm.so.6 libstdc++.so.6 libgcc_s.so.1 libvulkan.so.1 libdrm.so.2 libz.so.1"

do_compile:append() {
	b=${B}/bundle/slam
	rm -rf ${B}/bundle
	install -d $b/lib $b/share
	install -m 0755 $(readlink -f ${B}/libbasalt.so) $b/lib/libbasalt.so
	${STRIP} --strip-unneeded $b/lib/libbasalt.so
	for l in ${OQVR_SLAM_LIBS}; do
		install -m 0755 $(readlink -f ${STAGING_LIBDIR}/$l) $b/lib/$l
		${STRIP} --remove-section=.comment --remove-section=.note --strip-unneeded $b/lib/$l
	done
	# OpenCV's libraries that libbasalt.so needs, and the ones they need, from its prefix (their GNU build IDs stay:
	# the root image replaces them with its own copies of the same build, oqvr-root-bundles).
	cv=${STAGING_LIBDIR}/oqvr-opencv/lib
	added=1
	while [ $added = 1 ]; do
		added=0
		for f in $b/lib/*.so*; do
			for n in $(${READELF} -d $f | sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p'); do
				[ ! -f $b/lib/$n ] && [ -e $cv/$n ] || continue
				install -m 0755 $(readlink -f $cv/$n) $b/lib/$n
				${STRIP} --remove-section=.comment --remove-section=.note --strip-unneeded $b/lib/$n
				added=1
			done
		done
	done
	ls $b/lib/libopencv_core.so.* > /dev/null || bbfatal "libbasalt.so does not link OpenCV's shared libraries"
	# Every library the add-on needs is in it or in the runtime bundle, and none names a library path.
	for f in $b/lib/*.so*; do
		for n in $(${READELF} -d $f | sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p'); do
			case " ${OQVR_SLAM_SHARED} " in *" $n "*) continue ;; esac
			[ -f $b/lib/$n ] || bbfatal "$f needs $n, not in the slam bundle"
		done
		! ${READELF} -d $f | grep -qE '\((RPATH|RUNPATH)\)' || bbfatal "$f has a run path"
	done
	install -m 0644 ${UNPACKDIR}/basalt-q2.toml.in $b/share/basalt-q2.toml.in
	# Basalt's VIO settings for Monado's tracking, unchanged.
	install -m 0644 ${S}/data/msd/msdmo_config.json $b/share/basalt-q2-config.json
	{
		echo "slam add-on: libbasalt.so (VIT) and its libraries, for the SLAM-enabled Monado runtime"
		echo "basalt_commit ${SRCREV_basalt}"
		echo "basalt_patches $(cd ${UNPACKDIR} && ls *.patch | LC_ALL=C sort | tr '\n' ' ')"
		echo "basalt_sub thirdparty/basalt-headers ${SRCREV_headers}"
		echo "basalt_sub thirdparty/opengv ${SRCREV_opengv}"
		echo "basalt_sub thirdparty/CLI11 ${SRCREV_cli11}"
		echo "basalt_sub thirdparty/magic_enum ${SRCREV_magicenum}"
		echo "basalt_sub thirdparty/basalt-headers/thirdparty/Sophus ${SRCREV_sophus}"
		echo "basalt_sub thirdparty/basalt-headers/thirdparty/cereal ${SRCREV_cereal}"
		echo "basalt_sub thirdparty/basalt-headers/thirdparty/eigen ${SRCREV_eigen}"
		echo "opencv 4.10.0 shared modules core,imgproc,imgcodecs,highgui,video,calib3d,features2d,flann"
		echo "build meta-oqvr (${DISTRO} ${DISTRO_VERSION}, ${TARGET_SYS}); gcc $(${CC} -dumpversion)"
		echo "files:"
		(cd $b && find lib share -type f | LC_ALL=C sort | xargs sha256sum | sed 's/^/  /')
	} > $b/BUILD-INFO.txt
	(cd ${B}/bundle && find slam -type f | LC_ALL=C sort | xargs sha256sum) > ${B}/SHA256SUMS.slam
	mv ${B}/SHA256SUMS.slam $b/SHA256SUMS
	oqvr_bundle_tar ${B}/bundle slam ${B}/slam.tar.xz
}

# The package: the slam bundle's tree, sharing the image's OpenCV, TBB and fmt. In the sysroot (${PN}-dev):
# libbasalt.so, for the runtime's link check.
OQVR_BUNDLE_TAR = "slam.tar.xz"
OQVR_BUNDLE_SHARED = "oqvr-opencv tbb fmt"
require recipes-oqvr/oqvr-root-bundles/oqvr-bundle-package.inc
do_install() {
	oqvr_bundle_install
	install -d ${D}${libdir}/oqvr-basalt
	install -m 0755 ${B}/bundle/slam/lib/libbasalt.so ${D}${libdir}/oqvr-basalt/
}
FILES:${PN}-dev += "${libdir}/oqvr-basalt"
SYSROOT_DIRS += "${libdir}/oqvr-basalt"
INSANE_SKIP:${PN}-dev += "file-rdeps dev-elf libdir already-stripped"

OQVR_DEPLOY_FILES = "slam.tar.xz"

# One heavy C++ compile at a time (oqvr.conf OQVR_HEAVY_CXX_LOCK).
do_compile[lockfiles] += "${OQVR_HEAVY_CXX_LOCK}"
