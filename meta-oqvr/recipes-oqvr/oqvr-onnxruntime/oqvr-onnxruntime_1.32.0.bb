# SPDX-License-Identifier: GPL-3.0-or-later
SUMMARY = "ONNX Runtime 1.32, CPU only, shared: the inference library of Monado's hand tracker"
DESCRIPTION = "ONNX Runtime's C and C++ API with the default CPU execution provider (MLAS), built as \
libonnxruntime.so.1 for Monado's Mercury hand tracker (oqvr-monado PACKAGECONFIG handtracking, OQVR_HANDS). Every \
dependency ONNX Runtime's CMake would download (cmake/deps.txt) is a SRC_URI here and reaches CMake through its local \
mirror directory, so ONNX Runtime's own patches to them still apply and CMake still checks each one's SHA1 from \
deps.txt; they are linked into the library statically. protoc is protobuf-native, the same protobuf release as the \
one deps.txt names. Installed under its own prefix, like OpenCV and Ceres: the library in the package, headers, CMake \
and pkg-config files in -dev."
HOMEPAGE = "https://onnxruntime.ai"
# ONNX Runtime and what it links statically (ThirdPartyNotices.txt): abseil, ONNX, flatbuffers (Apache-2.0), protobuf,
# RE2 (BSD-3-Clause), cpuinfo (BSD-2-Clause), Boost.MP11 (BSL-1.0), date, GSL, SafeInt, nlohmann/json (MIT), Eigen
# (MPL-2.0, headers).
LICENSE = "MIT & Apache-2.0 & BSD-3-Clause & BSD-2-Clause & BSL-1.0 & MPL-2.0"
LIC_FILES_CHKSUM = "file://LICENSE;md5=0f7e3b1308cb5c00b372a6e78835732d \
                    file://ThirdPartyNotices.txt;md5=0273f4458ab21c4f04b2bf7b9c891f6c"

SRC_URI = "https://github.com/microsoft/onnxruntime/archive/refs/tags/v${PV}.tar.gz;downloadfilename=onnxruntime-${PV}.tar.gz"
SRC_URI[sha256sum] = "8bb6dde72d89509b8c014a440bf113505d86af99e8f143da3de1a3feb8132561"
S = "${UNPACKDIR}/onnxruntime-${PV}"

# The dependencies a CPU-only shared build without tests fetches, NAME=URL as in cmake/deps.txt of this release.
# Each lands in ${UNPACKDIR}/ort-deps under a name of its own (several upstream archives are just v<x>.zip);
# oqvr_ort_mirror lays them out as CMake's mirror expects. The sha256 of each is that of the archive whose SHA1
# deps.txt pins.
OQVR_ORT_DEPS = "\
    abseil_cpp=https://github.com/abseil/abseil-cpp/archive/refs/tags/20250814.0.zip \
    re2=https://github.com/google/re2/archive/refs/tags/2024-07-02.zip \
    date=https://github.com/HowardHinnant/date/archive/refs/tags/v3.0.1.zip \
    mp11=https://github.com/boostorg/mp11/archive/refs/tags/boost-1.82.0.zip \
    json=https://github.com/nlohmann/json/archive/refs/tags/v3.11.3.zip \
    microsoft_gsl=https://github.com/microsoft/GSL/archive/refs/tags/v4.2.1.zip \
    safeint=https://github.com/dcleblanc/SafeInt/archive/refs/tags/3.0.28.zip \
    flatbuffers=https://github.com/google/flatbuffers/archive/refs/tags/v23.5.26.zip \
    protobuf=https://github.com/protocolbuffers/protobuf/releases/download/v33.6/protobuf-33.6.tar.gz \
    onnx=https://github.com/onnx/onnx/archive/refs/tags/v1.23.2.zip \
    eigen=https://github.com/eigen-mirror/eigen/archive/bc3b39870ecb690a623a3f49149a358b95c5781d/eigen-bc3b39870ecb690a623a3f49149a358b95c5781d.zip \
    pytorch_cpuinfo=https://github.com/pytorch/cpuinfo/archive/66ee79c038d70dad9f08705b2c9b3e58f6d8f512.zip \
"
SRC_URI += "${@' '.join('%s;name=%s;unpack=0;subdir=ort-deps;downloadfilename=onnxruntime-dep-%s-%s' % (u, n, n, os.path.basename(u)) for n, u in (e.split('=', 1) for e in d.getVar('OQVR_ORT_DEPS').split()))}"
SRC_URI[abseil_cpp.sha256sum] = "b2bdcf6682d8cb53df365bcc5d6c318a22e55821d9978a10fdb61404c026daff"
SRC_URI[re2.sha256sum] = "a835fe55fbdcd8e80f38584ab22d0840662c67f2feb36bd679402da9641dc71e"
SRC_URI[date.sha256sum] = "f4300b96f7a304d4ef9bf6e0fa3ded72159f7f2d0f605bdde3e030a0dba7cf9f"
SRC_URI[mp11.sha256sum] = "81431bdc44c439a324e02c07ed067f8f556419fd86f2d8b486ff568df6aac899"
SRC_URI[json.sha256sum] = "04022b05d806eb5ff73023c280b68697d12b93e1b7267a0b22a1a39ec7578069"
SRC_URI[microsoft_gsl.sha256sum] = "c9291d95f5f6e5c561990d06a589b01d89e553d0f366f0ce723dd1788e7a6076"
SRC_URI[safeint.sha256sum] = "3ffbd9a2fdff45da77da3e7269e9aa512ea43bed5c38ce8fd8f3d1068a032c3f"
SRC_URI[flatbuffers.sha256sum] = "57bd580c0772fd1a726c34ab8bf05325293bc5f9c165060a898afa1feeeb95e1"
SRC_URI[protobuf.sha256sum] = "16498d7dc7967e9b100632138babd4b86b61592beeccdd556f67539d9c231355"
SRC_URI[onnx.sha256sum] = "8e1d61e61314c15fcb5a0b2ee512e7113428a47b4e7f0e525e22e9300981f938"
SRC_URI[eigen.sha256sum] = "851549d5c28971ba2ed322e764f3c05929235d37187caa252f0019e9755c6b89"
SRC_URI[pytorch_cpuinfo.sha256sum] = "b93044263ee072e9be3577bda52f48d5a4dd9fcb80091529471c8d2bfe59219d"
# GitHub release archives, checked by sha256.
INSANE_SKIP += "src-uri-bad"

# protoc runs on the build machine: protobuf-native is protobuf 33.6, the release deps.txt builds the library from.
DEPENDS = "protobuf-native"
inherit cmake python3native

OECMAKE_SOURCEPATH = "${S}/cmake"
OQVR_ORT_PREFIX = "${libdir}/oqvr-onnxruntime"
OQVR_ORT_MIRROR = "${WORKDIR}/ort-mirror"
# Upstream's targets build with warnings as errors for the compilers its CI uses; this distribution's compiler may warn
# where they do not. CMAKE_POLICY_VERSION_MINIMUM lets CMake 4 configure dependencies that still ask for older policies.
# cmake.bbclass sets FETCHCONTENT_FULLY_DISCONNECTED=ON, which makes FetchContent skip populating and then fail on
# the missing sources; EXTRA_OECMAKE comes after it, so OFF here lets FetchContent unpack, patch and check each
# dependency from the local mirror (file paths only: do_configure has no network). protobuf without zlib: its
# find_package(ZLIB) would find protobuf-native's zlib in the native sysroot and put that include directory, which
# also holds the native abseil and protobuf headers, ahead of the bundled ones (link fails on mismatched abseil).
EXTRA_OECMAKE = "-DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=${OQVR_ORT_PREFIX} --compile-no-warning-as-error \
    -DCMAKE_POLICY_VERSION_MINIMUM=3.5 -DFETCHCONTENT_QUIET=ON -DFETCHCONTENT_TRY_FIND_PACKAGE_MODE=NEVER \
    -DFETCHCONTENT_FULLY_DISCONNECTED=OFF \
    -Dprotobuf_WITH_ZLIB=OFF \
    -Donnxruntime_CMAKE_DEPS_MIRROR_DIR=${OQVR_ORT_MIRROR} \
    -DONNX_CUSTOM_PROTOC_EXECUTABLE=${STAGING_BINDIR_NATIVE}/protoc \
    -DPython3_EXECUTABLE=${PYTHON} -DPYTHON_EXECUTABLE=${PYTHON} \
    -Donnxruntime_BUILD_SHARED_LIB=ON -Donnxruntime_BUILD_UNIT_TESTS=OFF -Donnxruntime_BUILD_BENCHMARKS=OFF \
    -Donnxruntime_ENABLE_PYTHON=OFF -Donnxruntime_USE_KLEIDIAI=OFF -Donnxruntime_USE_XNNPACK=OFF \
    -Donnxruntime_ENABLE_LTO=OFF -DCMAKE_SKIP_INSTALL_RPATH=ON"

# The mirror: each fetched dependency at the path its deps.txt URL names, so FetchContent finds it there, applies
# ONNX Runtime's patch to it and checks deps.txt's SHA1. Every dependency deps.txt lists for this build must be there.
python oqvr_ort_mirror() {
    import shutil
    mirror = d.getVar('OQVR_ORT_MIRROR')
    src = os.path.join(d.getVar('UNPACKDIR'), 'ort-deps')
    shutil.rmtree(mirror, ignore_errors=True)
    want = dict(e.split('=', 1) for e in d.getVar('OQVR_ORT_DEPS').split())
    pinned = {}
    with open(os.path.join(d.getVar('S'), 'cmake', 'deps.txt')) as f:
        for line in f:
            parts = line.strip().split(';')
            if len(parts) == 3 and not parts[0].startswith('#'):
                pinned[parts[0]] = parts[1]
    for name, url in sorted(want.items()):
        if pinned.get(name) != url:
            bb.fatal('onnxruntime: %s is %s here, %s in deps.txt' % (name, url, pinned.get(name)))
        path = os.path.join(mirror, url[len('https://'):])
        os.makedirs(os.path.dirname(path), exist_ok=True)
        os.symlink(os.path.join(src, 'onnxruntime-dep-%s-%s' % (name, os.path.basename(url))), path)
}
do_configure[prefuncs] += "oqvr_ort_mirror"

do_install:append() {
	ls ${D}${OQVR_ORT_PREFIX}/lib/libonnxruntime.so.1* > /dev/null || bbfatal "onnxruntime installed no libonnxruntime.so.1"
	[ -f ${D}${OQVR_ORT_PREFIX}/include/onnxruntime/onnxruntime_cxx_api.h ] || bbfatal "onnxruntime installed no C++ API header"
	rm -rf ${D}${OQVR_ORT_PREFIX}/bin
	# The bridge ONNX Runtime loads only for execution providers built as separate libraries; this build has none.
	rm -f ${D}${OQVR_ORT_PREFIX}/lib/libonnxruntime_providers_shared.so
	# Upstream links the library with RUNPATH $ORIGIN (its directory, where it looks for provider libraries); any
	# other run path would name a directory of this build.
	for f in ${D}${OQVR_ORT_PREFIX}/lib/lib*.so.*; do
		[ -L $f ] && continue
		rp=$(${READELF} -d $f | sed -n 's/.*(\(RPATH\|RUNPATH\)).*\[\(.*\)\]/\2/p')
		[ -z "$rp" ] || [ "$rp" = '$ORIGIN' ] || bbfatal "onnxruntime installed $f with run path $rp"
	done
}

PACKAGES = "${PN}-dbg ${PN} ${PN}-dev"
# The prefix is ${libdir}/${BPN}, which the default FILES:${PN} would take: the package has the versioned library,
# -dev the headers, the CMake and pkg-config files and the link name (sysroot only, never in an image).
FILES:${PN} = "${OQVR_ORT_PREFIX}/lib/lib*.so.*"
FILES:${PN}-dev = "${OQVR_ORT_PREFIX}"
SYSROOT_DIRS += "${OQVR_ORT_PREFIX}"
INSANE_SKIP:${PN}-dev += "buildpaths"

# One heavy C++ compile at a time (oqvr.conf OQVR_HEAVY_CXX_LOCK).
do_compile[lockfiles] += "${OQVR_HEAVY_CXX_LOCK}"
