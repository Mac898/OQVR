# SPDX-License-Identifier: GPL-3.0-or-later
SUMMARY = "DepotDownloader: downloads Steam depots (a pinned game version) with the user's own Steam login"
DESCRIPTION = "SteamRE's DepotDownloader release for linux-arm64, a self-contained .NET single-file program (the .NET \
runtime inside it): the games image fetches a pinned Beat Saber depot with it, using the user's own login. The \
binary is the upstream release (no .NET SDK in this build); the source of the same tag is fetched next to it so the \
build's source archive carries it."
HOMEPAGE = "https://github.com/SteamRE/DepotDownloader"
# DepotDownloader: GPL-2.0-only (its LICENSE); SteamKit2 LGPL-2.1-only; the bundled .NET runtime MIT.
LICENSE = "GPL-2.0-only & LGPL-2.1-only & MIT"
LIC_FILES_CHKSUM = "file://LICENSE;md5=b234ee4d69f5fce4486a80fdaf4a4263"

SRC_URI = "https://github.com/SteamRE/DepotDownloader/releases/download/DepotDownloader_${PV}/DepotDownloader-linux-arm64.zip;name=bin;subdir=${BP} \
    git://github.com/SteamRE/DepotDownloader.git;protocol=https;nobranch=1;name=src;destsuffix=${BP}/source \
"
SRC_URI[bin.sha256sum] = "d9fb612ccebc1db8eeea3b4045d2221ec70431381393ce908fb72f01d4f9c812"
# The tag DepotDownloader_3.4.0.
SRCREV_src = "c553ef4d60c00a4f5fd16c9fe017f569001589ff"
SRCREV_FORMAT = "src"
INSANE_SKIP += "src-uri-bad"
S = "${UNPACKDIR}/${BP}"

COMPATIBLE_HOST = "aarch64.*-linux"
python () {
    if d.getVar('OQVR_GAMES') != '1':
        raise bb.parse.SkipRecipe('the games image is off (OQVR_GAMES != 1)')
}

do_configure[noexec] = "1"
do_compile[noexec] = "1"

do_install() {
	install -D -m 0755 ${S}/DepotDownloader ${D}${libexecdir}/depotdownloader/DepotDownloader
	install -D -m 0644 ${S}/LICENSE ${D}${datadir}/licenses/depotdownloader/LICENSE
}

FILES:${PN} = "${libexecdir}/depotdownloader ${datadir}/licenses/depotdownloader"
# A self-contained .NET program: it opens the C runtime, libstdc++, OpenSSL and zlib by name (no ICU: it runs in .NET's
# invariant globalization mode when libicu is missing).
RDEPENDS:${PN} = "libstdc++ libgcc openssl zlib ca-certificates"
INHIBIT_PACKAGE_STRIP = "1"
INHIBIT_PACKAGE_DEBUG_SPLIT = "1"
INSANE_SKIP:${PN} += "already-stripped ldflags textrel file-rdeps"
