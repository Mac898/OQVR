# SPDX-License-Identifier: GPL-3.0-or-later
SUMMARY = "Release root image (rootfs.sqfs): the read-only root the headset mounts at /stage2"
LICENSE = "GPL-3.0-or-later"

inherit core-image

# The base only, for now. Each step adds its packages here and is compared with the current image by its
# listing (rootfs/build-image.py's CONTENTS.txt).
IMAGE_INSTALL = " \
    packagegroup-core-boot \
    oqvr-ctrllink \
    oqvr-cam \
    oqvr-lobby \
    oqvr-ssh \
"
# The decoder test tool (oqvr-vdec) is deployed for its test bundle, not installed: the release root has no test
# tools. Next: the kernel's module tree; then mesa-vulkan-drivers
# (Turnip), monado-oqvr, oqvr-slam, wivrn-oqvr. Tools of the current Alpine root (rootfs/packages.txt):
# python3, strace, evtest, i2c-tools, usbutils, pciutils, iproute2, tcpdump, file, xxd, dtc, alsa-utils,
# wpa-supplicant, util-linux, vulkan-tools, drm-info.

IMAGE_FEATURES = ""
IMAGE_LINGUAS = ""
IMAGE_FSTYPES = "squashfs"
# No password login at all (rootfs/build-image.py locks every account the same way); a root password reaches the
# headset as a hash at run time.
inherit extrausers
EXTRA_USERS_PARAMS = "usermod -p '*' root;"

# The module tree's firmware/ stays an empty mount point: firmware is the headset's own, read at run time.
remove_module_firmware() {
	for d in ${IMAGE_ROOTFS}${nonarch_base_libdir}/modules/*/; do
		[ -d "$d" ] || continue
		if [ -d "$d/firmware" ]; then
			find "$d/firmware" -mindepth 1 -delete
		else
			install -d "$d/firmware"
		fi
	done
}
ROOTFS_POSTPROCESS_COMMAND += "remove_module_firmware;"
