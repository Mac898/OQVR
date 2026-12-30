# SPDX-License-Identifier: GPL-3.0-or-later
SUMMARY = "The games image (games.sqfs): bs-arm64, Xwayland and the libraries of GE-Proton and the Steam client as one read-only root"
DESCRIPTION = "A complete glibc root from the same build as the release root image, apart from it: the launcher \
(oqvr-games, in the root image) mounts it read-only from the app's read-write volume and runs Xwayland, Valve's Steam \
client and the game (on GE-Proton, in the user's home) inside it as an unprivileged user, with the root image's Monado \
service, its runtime manifest, WayVR's Wayland socket and the user's home bound in. Not in the root image the app carries; a file of its own in the release set."
LICENSE = "GPL-3.0-or-later"

inherit image features_check
REQUIRED_DISTRO_FEATURES = "wayland x11 vulkan"

python () {
    if d.getVar('OQVR_GAMES') != '1':
        raise bb.parse.SkipRecipe('the games image is off (OQVR_GAMES != 1)')
}

# No init, kernel, package manager or login: it is never booted, only entered by the launcher's units.
IMAGE_INSTALL = "packagegroup-oqvr-games oqvr-games-root"
IMAGE_FEATURES = ""
IMAGE_LINGUAS = ""
IMAGE_FSTYPES = "squashfs"
# The headset kernel decompresses zlib only (conf/machine/quest2.conf); the machine's block size and no xattrs.
EXTRA_IMAGECMD:squashfs = "-b 131072 -no-xattrs"
# Every account locked; at run time the units bind the root image's /etc/passwd and /etc/group over these.
inherit extrausers
EXTRA_USERS_PARAMS = "usermod -p '*' root;"

# The mount points of what the units bind in (the root's read-only image is a squashfs: they must exist in it).
games_mount_points() {
	for d in opt/oqvr home/oqvr-game run/oqvr-games run/oqvr-games-ipc run/oqvr-steamvr-ipc run/oqvr-wayvr tmp; do
		install -d ${IMAGE_ROOTFS}/$d
	done
	# machine-id and resolv.conf come from the root image at run time.
	touch ${IMAGE_ROOTFS}${sysconfdir}/machine-id
	rm -f ${IMAGE_ROOTFS}${sysconfdir}/resolv.conf
	touch ${IMAGE_ROOTFS}${sysconfdir}/resolv.conf
}
ROOTFS_POSTPROCESS_COMMAND += "games_mount_points;"
