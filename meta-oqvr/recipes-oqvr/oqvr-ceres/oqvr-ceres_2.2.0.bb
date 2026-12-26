# SPDX-License-Identifier: GPL-3.0-or-later
SUMMARY = "Ceres Solver, shared, for Monado's constellation tracker"
DESCRIPTION = "Ceres Solver for the Monado runtime and service: one shared library, miniglog, no gflags, \
SuiteSparse, LAPACK or CUDA, Eigen's sparse Cholesky. Installed under its own prefix: the library in the package, \
which the image carries once for the bundles that hold it and the service."
HOMEPAGE = "http://ceres-solver.org"
LICENSE = "BSD-3-Clause"
LIC_FILES_CHKSUM = "file://LICENSE;md5=3585a26c9cd9ec0cb36a7d65542878ca"

SRC_URI = "https://github.com/ceres-solver/ceres-solver/archive/refs/tags/${PV}.tar.gz;downloadfilename=ceres-solver-${PV}.tar.gz \
           file://0001-no-fake-jacobian-in-the-library.patch"
SRC_URI[sha256sum] = "12efacfadbfdc1bbfa203c236e96f4d3c210bed96994288b3ff0c8e7c6f350d4"
# GitHub release archives, checked by sha256 (the ones the upstream build pins).
INSANE_SKIP += "src-uri-bad"
S = "${UNPACKDIR}/ceres-solver-${PV}"

DEPENDS = "libeigen"
inherit cmake

OQVR_CERES_PREFIX = "${libdir}/oqvr-ceres"
EXTRA_OECMAKE = "-DCMAKE_INSTALL_PREFIX=${OQVR_CERES_PREFIX} \
    -DBUILD_SHARED_LIBS=ON -DMINIGLOG=ON -DGFLAGS=OFF -DSUITESPARSE=OFF -DLAPACK=OFF -DUSE_CUDA=OFF \
    -DEIGENSPARSE=ON -DEIGENMETIS=OFF -DSCHUR_SPECIALIZATIONS=OFF -DBUILD_TESTING=OFF -DBUILD_EXAMPLES=OFF \
    -DBUILD_BENCHMARKS=OFF -DBUILD_DOCUMENTATION=OFF -DPROVIDE_UNINSTALL_TARGET=OFF -DEXPORT_BUILD_DIR=OFF -DCMAKE_SKIP_INSTALL_RPATH=ON"

PACKAGES = "${PN}-dbg ${PN} ${PN}-dev"
# The prefix is ${libdir}/${BPN}, which the default FILES:${PN} would take: the package has the versioned library,
# -dev the headers, the CMake package and the link name (sysroot only, never in an image).
FILES:${PN} = "${OQVR_CERES_PREFIX}/lib/lib*.so.*"
FILES:${PN}-dev = "${OQVR_CERES_PREFIX}"
SYSROOT_DIRS += "${OQVR_CERES_PREFIX}"
# -dev's CMake package and -src's sources as unpacked name the build directories.
INSANE_SKIP:${PN}-dev += "buildpaths"
INSANE_SKIP:${PN}-src += "buildpaths"

do_install:append() {
	ls ${D}${OQVR_CERES_PREFIX}/lib/libceres.so.* > /dev/null || bbfatal "Ceres installed no shared libceres"
	[ -z "$(find ${D}${OQVR_CERES_PREFIX} -name '*.a')" ] || bbfatal "Ceres installed static archives in a shared build"
	# No run path in the installed libraries: the bundles and the image find them by their own directories.
	for f in ${D}${OQVR_CERES_PREFIX}/lib/lib*.so.*; do
		[ -L $f ] && continue
		! ${READELF} -d $f | grep -qE '\((RPATH|RUNPATH)\)' || bbfatal "Ceres installed $f with a run path"
	done
}
