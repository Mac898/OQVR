# SPDX-License-Identifier: GPL-3.0-or-later
SUMMARY = "bs-arm64: the native Windows ARM64 runtime for Beat Saber (its DLLs, DXVK and installer), for GE-Proton"
DESCRIPTION = "DaVarga's bs-arm64 at its v0.5.1 tip, built with its own build.sh steps from sources the fetcher \
provides (the script downloads nothing here) against the Proton the games launcher fetches on the headset \
(OQVR_GAMES_PROTON_TAG, conf/distro/include/oqvr-games.inc): the PE halves of that Proton's lsteamclient and \
wineopenxr (lsteamclient_a64, wineopenxr_a64; built from its tree with its own patches applied, as its build does, so \
their unix calls match its lsteamclient.so and wineopenxr.so), a small steam_api64, the patched Windows OpenXR loader, \
DXVK's d3d11 and dxgi with bs-arm64's patches, Mono's zlib helper, BSIPA's Doorstop, MonoMod.Core, a LIV bridge stub \
and a private Wine C++ runtime, all PE ARM64 from llvm-mingw-native. Wine's tools and headers and the C++ runtime \
come from bs-arm64's own Wine pin. Installed with its installer (python) in its release layout (OQVR_BS_ARM64_DIR), \
its versions.env naming that Proton. Not in it, and never part of a build: the game, Unity's ARM64 player and Unity's \
OpenXR plugin, which the installer downloads on the headset."
HOMEPAGE = "https://github.com/DaVarga/bs-arm64"
# bs-arm64: MIT; its patches and the DLLs follow the projects they come from (its docs/LEGAL.md): Wine and Proton's
# lsteamclient and wineopenxr LGPL-2.1-or-later and BSD-3-Clause, compiled against the Steamworks SDK headers in
# Proton's tree (Valve's SDK licence); the OpenXR loader Apache-2.0; DXVK zlib; Mono's helper MIT with zlib (Zlib);
# Doorstop CC0-1.0; MonoMod.Core MIT.
LICENSE = "MIT & LGPL-2.1-or-later & BSD-3-Clause & Apache-2.0 & Zlib & CC0-1.0 & Steamworks-SDK"
LICENSE:${PN} = "MIT & LGPL-2.1-or-later & BSD-3-Clause & Apache-2.0 & Zlib & CC0-1.0 & Steamworks-SDK"
LICENSE:${PN}-dxvk = "Zlib"
LIC_FILES_CHKSUM = "file://LICENSE;md5=c28729dc97e26d6cf6c9cf269674a920 \
    file://deps/dxvk/LICENSE;md5=e1c22399f5cab679bedf6fb87b8ed4a4 \
    file://deps/proton/LICENSE.proton;md5=8c530518e0848ebc67d35dbd68d1a17b \
    file://deps/proton/lsteamclient/LICENSE;md5=b6b691ce6a887c79649365b5aa2db15b \
    file://deps/wine/COPYING.LIB;md5=6ab17b41640564434dda85c06b7124f7 \
    file://deps/OpenXR-SDK/LICENSE;md5=3b83ef96387f14655fc854ddc3c6bd57 \
    file://deps/mono-LICENSE;md5=f815b59fe41d3bd82da1b0fa87ffcd9f"
NO_GENERIC_LICENSE[Steamworks-SDK] = "deps/proton/lsteamclient/LICENSE"
# The Steamworks SDK parts (lsteamclient_a64, steam_api64) build only when the builder accepts Valve's SDK licence:
# LICENSE_FLAGS_ACCEPTED += "steamworks-sdk" (build.sh passes LICENSE_FLAGS_ACCEPTED from its environment).
LICENSE_FLAGS = "steamworks-sdk"

# bs-arm64's versions.env pins for everything but Proton; Proton is the games image's (oqvr-games.inc).
SRC_URI = "git://github.com/DaVarga/bs-arm64.git;protocol=https;branch=master;name=bs;destsuffix=bs-arm64 \
    file://0001-lsteamclient-link-xinput.patch \
    file://0002-extra-compiler-flags-for-the-Wine-modules.patch \
    git://github.com/GloriousEggroll/proton-ge-custom.git;protocol=https;nobranch=1;name=proton;destsuffix=bs-arm64/deps/proton \
    git://github.com/ValveSoftware/wine.git;protocol=https;nobranch=1;name=wine;destsuffix=bs-arm64/deps/wine \
    gitsm://github.com/ValveSoftware/dxvk.git;protocol=https;nobranch=1;name=dxvk;destsuffix=bs-arm64/deps/dxvk \
    git://github.com/KhronosGroup/OpenXR-SDK.git;protocol=https;nobranch=1;name=openxr;destsuffix=bs-arm64/deps/OpenXR-SDK \
    git://github.com/nike4613/BeatSaber-IPA-Reloaded.git;protocol=https;nobranch=1;name=bsipa;destsuffix=bs-arm64/deps/bsipa \
    https://github.com/madler/zlib/releases/download/v1.3.1/zlib-1.3.1.tar.gz;name=zlib;subdir=bs-arm64/deps \
    https://raw.githubusercontent.com/Unity-Technologies/mono/75711b4363fa58f05f953b3f95400d4d61c0ca35/support/zlib-helper.c;name=zhelper;subdir=bs-arm64/deps \
    https://raw.githubusercontent.com/Unity-Technologies/mono/75711b4363fa58f05f953b3f95400d4d61c0ca35/LICENSE;name=monolic;downloadfilename=mono-LICENSE;subdir=bs-arm64/deps \
    https://api.nuget.org/v3-flatcontainer/monomod.core/1.3.4/monomod.core.1.3.4.nupkg;name=monomod;unpack=0 \
"
SRCREV_bs = "4989fdbd7f4311ff0f603f54cc7c0d5cd4dc8802"
SRCREV_proton = "${OQVR_GAMES_PROTON_COMMIT}"
SRCREV_wine = "dc26e61847081a1b5cb0733dc30feba6ee575482"
SRCREV_dxvk = "a6764047e587178283fcde4073ae6e1410af594f"
SRCREV_openxr = "b0f74cf999bae471d22c94985ff8ec03bb56ac07"
SRCREV_bsipa = "977051a82d200314a9d944a0be54fece2c313115"
SRCREV_FORMAT = "bs_proton_wine_dxvk_openxr_bsipa"
SRC_URI[zlib.sha256sum] = "9a93b2b7dfdac77ceba5a558a580e74667dd6fede4585b91eefb60f03b72df23"
SRC_URI[zhelper.sha256sum] = "e0ef8fd678ad2215c6f73eb08f3c77d8651af0aa16eea9d94cd29f7bac444634"
SRC_URI[monolic.sha256sum] = "844242559dbdb96cb9cbe103b06c2bc8a349f19ad0b89d5c3cf830a8914333f6"
SRC_URI[monomod.sha256sum] = "0f08611a1086feacd2434c3d90cb15e311b0c99aa4ad6cfe53277dfd6d8c6ad3"
# Release archives and raw files of upstream repositories, checked by sha256.
INSANE_SKIP += "src-uri-bad"
S = "${UNPACKDIR}/bs-arm64"
B = "${S}"

DEPENDS = "llvm-mingw-native python3-native meson-native ninja-native cmake-native glslang-native perl-native \
    autoconf-native automake-native flex-native bison-native"

inherit features_check
REQUIRED_DISTRO_FEATURES = "x11 vulkan"

python () {
    if d.getVar('OQVR_GAMES') != '1':
        raise bb.parse.SkipRecipe('the games image is off (OQVR_GAMES != 1)')
}

# PE files and a Python installer: aarch64-only, nothing linked against the target's libraries.
PACKAGE_ARCH = "${TUNE_PKGARCH}"
OQVR_BS_ARM64_DIR = "/opt/bs-arm64"
OQVR_BS_ARM64_VERSION = "v0.5.1"
TC_DIR = "${STAGING_LIBDIR_NATIVE}/llvm-mingw"
# build.sh's steps without toolchain and fetch (the sources are in deps/), in its order.
OQVR_BS_ARM64_STEPS = "wine-tools lsteamclient wineopenxr steam-api openxr-loader dxvk monoposixhelper doorstop \
    monomod liv-bridge wine-runtime"

# The Proton tree as that Proton's build has it: its build applies its own patches to wineopenxr (in that directory)
# and lsteamclient (at the top) before compiling them (its patches/protonprep-valve-staging.sh), and its
# lsteamclient.so and wineopenxr.so were built from the patched sources.
do_proton_patches() {
	p=${S}/deps/proton
	for f in $p/patches/wineopenxr/*.patch; do
		(cd $p/wineopenxr && patch -Np1 --no-backup-if-mismatch -s < $f) || bbfatal "bs-arm64: $f does not apply"
	done
	for f in $p/patches/lsteamclient/*.patch; do
		(cd $p && patch -Np1 --no-backup-if-mismatch -s < $f) || bbfatal "bs-arm64: $f does not apply"
	done
}
addtask proton_patches after do_patch before do_configure
do_proton_patches[depends] += "patch-native:do_populate_sysroot"

do_configure() {
	# The pins this recipe fetched are bs-arm64's own, but for Proton.
	. ${S}/versions.env
	[ "$WINE_COMMIT" = "${SRCREV_wine}" ] && [ "$DXVK_COMMIT" = "${SRCREV_dxvk}" ] \
		&& [ "$BSIPA_COMMIT" = "${SRCREV_bsipa}" ] && [ "$ZLIB_VERSION" = 1.3.1 ] && [ "$MONOMOD_CORE_VERSION" = 1.3.4 ] \
		&& [ "$LLVM_MINGW_VERSION" = "${OQVR_LLVM_MINGW_VERSION}" ] \
		|| bbfatal "bs-arm64: versions.env names other pins than this recipe"
	[ "$(git -C ${S}/deps/OpenXR-SDK describe --tags --exact-match 2>/dev/null)" = "$OPENXR_SDK_TAG" ] \
		|| bbfatal "bs-arm64: OpenXR-SDK is not $OPENXR_SDK_TAG"
	# The toolchain step is skipped when deps/llvm-mingw has the compiler; MonoMod's step when its package is there.
	ln -sfn ${TC_DIR} ${S}/deps/llvm-mingw
	install -d ${S}/deps/monomod-core-$MONOMOD_CORE_VERSION
	cp ${DL_DIR}/monomod.core.$MONOMOD_CORE_VERSION.nupkg ${S}/deps/monomod-core-$MONOMOD_CORE_VERSION/
}
OQVR_LLVM_MINGW_VERSION = "20260922"

# build.sh compiles for the build host (Wine's tools) and for Windows (llvm-mingw); none of the target's compiler
# settings may reach it, so it runs in a clean environment with the native tools on PATH.
do_compile() {
	cores=$(echo "${PARALLEL_MAKE}" | sed -n 's/.*-j *\([0-9][0-9]*\).*/\1/p')
	# build.sh runs as many jobs as nproc says: the recipe's parallelism instead.
	install -d ${WORKDIR}/bs-bin ${WORKDIR}/tmp
	printf '#!/bin/sh\necho %s\n' "${cores:-4}" > ${WORKDIR}/bs-bin/nproc
	# ninja does not ask nproc.
	printf '#!/bin/sh\nexec %s -j %s "$@"\n' "${STAGING_BINDIR_NATIVE}/ninja" "${cores:-4}" > ${WORKDIR}/bs-bin/ninja
	chmod 0755 ${WORKDIR}/bs-bin/nproc ${WORKDIR}/bs-bin/ninja
	# Wine's assert() and debug information name the source files: not by the build directory.
	map="-ffile-prefix-map=${WORKDIR}=/usr/src/bs-arm64"
	(cd ${S} && env -i PATH="${WORKDIR}/bs-bin:${TC_DIR}/bin:${PATH}" HOME="${WORKDIR}" LANG=C.UTF-8 \
		TMPDIR="${WORKDIR}/tmp" SOURCE_DATE_EPOCH="${SOURCE_DATE_EPOCH}" \
		BS_ARM64_PE_CFLAGS="$map" CROSSCFLAGS="-g -O2 $map" bash ./build.sh ${OQVR_BS_ARM64_STEPS}) \
		|| bbfatal "bs-arm64: build.sh failed"
	for f in lsteamclient_a64.dll wineopenxr_a64.dll steam_api64.dll openxr_loader.dll dxgi.dll d3d11.dll \
		MonoPosixHelper.dll winhttp.dll MonoMod.Core.dll LIV_Bridge.dll ucrtbs64.dll vcruntime140.dll msvcp140.dll; do
		[ -s ${S}/out/$f ] || bbfatal "bs-arm64: no out/$f"
	done
}

# The release layout its installer expects (bs_arm64/pins.py): bs-arm64.sh, bs_arm64/, versions.env, VERSION and
# the DLLs side by side; the upstream licences under licenses/. The installed versions.env names the Proton these
# DLLs were built for, so the installer accepts that Proton only (as a bs-arm64 pin set for another Proton does).
do_install() {
	o=${D}${OQVR_BS_ARM64_DIR}
	install -d $o/licenses
	install -m 0644 ${S}/out/*.dll $o/
	install -m 0755 ${S}/install/bs-arm64.sh $o/
	cp -R --no-preserve=ownership ${S}/install/bs_arm64 $o/
	find $o/bs_arm64 -name __pycache__ -prune -exec rm -rf {} +
	sed -e 's/^PROTON_TAG=.*/PROTON_TAG=${OQVR_GAMES_PROTON_TAG}/' \
		-e 's/^PROTON_TAGS=.*/PROTON_TAGS="${OQVR_GAMES_PROTON_TAG}"/' ${S}/versions.env > $o/versions.env
	grep -qx 'PROTON_TAGS="${OQVR_GAMES_PROTON_TAG}"' $o/versions.env || bbfatal "bs-arm64: versions.env has no PROTON_TAGS"
	chmod 0644 $o/versions.env
	echo "${OQVR_BS_ARM64_VERSION}" > $o/VERSION
	install -m 0644 ${S}/LICENSE $o/licenses/bs-arm64-LICENSE
	install -m 0644 ${S}/deps/proton/LICENSE.proton $o/licenses/proton-LICENSE
	install -m 0644 ${S}/deps/proton/lsteamclient/LICENSE $o/licenses/steamworks-sdk-LICENSE
	install -m 0644 ${S}/deps/wine/COPYING.LIB $o/licenses/wine-COPYING.LIB
	install -m 0644 ${S}/deps/dxvk/LICENSE $o/licenses/dxvk-LICENSE
	install -m 0644 ${S}/deps/OpenXR-SDK/LICENSE $o/licenses/openxr-sdk-LICENSE
	install -m 0644 ${S}/deps/mono-LICENSE $o/licenses/mono-LICENSE
	(cd $o && sha256sum *.dll > SHA256SUMS)
}

PACKAGES = "${PN}-dxvk ${PN}"
FILES:${PN}-dxvk = "${OQVR_BS_ARM64_DIR}/d3d11.dll ${OQVR_BS_ARM64_DIR}/dxgi.dll ${OQVR_BS_ARM64_DIR}/licenses/dxvk-LICENSE"
FILES:${PN} = "${OQVR_BS_ARM64_DIR}"
RDEPENDS:${PN} = "${PN}-dxvk python3-core python3-json python3-compression python3-netclient \
    python3-shell python3-io python3-logging"

# PE files are not ELF; the Python installer is architecture-independent.
INSANE_SKIP:${PN} += "arch file-rdeps"
INSANE_SKIP:${PN}-dxvk += "arch"

# One heavy compile at a time (oqvr.conf OQVR_HEAVY_CXX_LOCK).
do_compile[lockfiles] += "${OQVR_HEAVY_CXX_LOCK}"
