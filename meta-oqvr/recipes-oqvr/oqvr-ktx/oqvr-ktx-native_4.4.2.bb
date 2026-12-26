# SPDX-License-Identifier: GPL-3.0-or-later
SUMMARY = "The KTX-Software ktx tool, for the streaming client's texture assets at build time"
DESCRIPTION = "KTX-Software at the release the client pins for libktx, tools only."
HOMEPAGE = "https://github.com/KhronosGroup/KTX-Software"
LICENSE = "Apache-2.0"
LIC_FILES_CHKSUM = "file://LICENSE.md;md5=d8f76b87ccce42cb2b0fb788571f5ba3"

SRC_URI = "https://github.com/KhronosGroup/KTX-Software/archive/refs/tags/v${PV}.tar.gz;downloadfilename=KTX-Software-${PV}.tar.gz"
SRC_URI[sha256sum] = "9412cb45045a503005acd47d98f9e8b47154634a50b4df21e17a1dfa8971d323"
# GitHub release archives, checked by sha256 (the ones the upstream build pins).
INSANE_SKIP += "src-uri-bad"
S = "${UNPACKDIR}/KTX-Software-${PV}"

inherit cmake native

EXTRA_OECMAKE = "-DCMAKE_BUILD_TYPE=Release -DKTX_FEATURE_TOOLS=ON -DKTX_FEATURE_TESTS=OFF \
    -DKTX_FEATURE_LOADTEST_APPS=OFF -DKTX_FEATURE_DOC=OFF -DKTX_FEATURE_GL_UPLOAD=OFF -DKTX_FEATURE_VK_UPLOAD=OFF \
    -DKTX_FEATURE_JNI=OFF -DKTX_FEATURE_PY=OFF -DBASISU_SUPPORT_OPENCL=OFF"
