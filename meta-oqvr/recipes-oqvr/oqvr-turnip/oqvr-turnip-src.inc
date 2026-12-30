# SPDX-License-Identifier: GPL-3.0-or-later
# Mesa at the Turnip commit and patches the headset runs: oqvr-turnip (the bundle) and oqvr-turnip-wsi (the games
# image's driver) build the same source.
HOMEPAGE = "https://mesa3d.org"
# The recipe's output is the bundle: Mesa, and the glibc, libdrm and zlib it carries.
LICENSE = "MIT & LGPL-2.1-or-later & Zlib"
LIC_FILES_CHKSUM = "file://docs/license.rst;md5=ffe678546d4337b732cfd12262e6af11"

SRC_URI = "git://gitlab.freedesktop.org/mesa/mesa.git;protocol=https;branch=main \
           file://0001-tu-Check-the-copied-plane-for-R8G8-tile-layout-in-im.patch \
           file://0002-freedreno-fdl-Rework-R8G8-format-detection.patch \
           file://0003-freedreno-fdl-Fix-R10X6_UNORM-UBWC-block-size.patch \
           file://0004-tu-Handle-NV12-and-P010-plane-formats-in-2D-path.patch \
           file://0005-tu-Disable-color-attachments-for-R10X6-formats.patch \
           file://0006-freedreno-fdl-Support-P010-formats.patch \
           file://0007-tu-msm-Add-TU_VM_BIND-0-to-leave-GPU-mappings-to-the.patch \
           file://0008-tu-drm-Align-the-address-of-large-buffers-to-2M-with.patch \
           file://0009-tu-Read-the-decoder-s-compressed-10-bit-pictures-TP1.patch \
           "
# The patches: P010 (VK_FORMAT_G10X6_B10X6R10X6_2PLANE_420_UNORM_3PACK16) sampling, so a 10-bit video decoder's
# output can be imported and sampled with a YCbCr conversion; Mesa merge request 45721, not merged yet.
# 0007 and 0008 are ours: 2M GPU pages where the kernel maps the buffers itself (msm.oqvr_gpu_2m_pages=1, or
# TU_VM_BIND=0 in a program's environment). Without either nothing changes.
# 0009 is ours: TU_TP10=1 reads the video decoder's compressed 10-bit pictures. Without it nothing changes.
SRCREV = "bffd91947efc1932da99aca69fc540d6d4201b0c"
PV = "26.3.0~devel"

DEPENDS = "libdrm zlib glslang-native bison-native flex-native \
           python3-mako-native python3-pyyaml-native python3-packaging-native"

# The driver's info string names the commit (git-bffd91947e); Mesa's Python generators iterate sets and dicts.
export MESA_GIT_SHA1_OVERRIDE = "${SRCREV}"
export PYTHONHASHSEED = "0"
