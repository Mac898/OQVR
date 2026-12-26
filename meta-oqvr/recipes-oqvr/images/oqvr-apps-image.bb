# SPDX-License-Identifier: GPL-3.0-or-later
SUMMARY = "The applications as a root of their own, with a package manager"
DESCRIPTION = "A complete root tree from the same build as the root image, apart from it: Monado's service, the WiVRn \
client, WayVR, Steam Link's programs and their libraries, with opkg and its package database, so that packages can \
be added to it and replaced in it. The root image carries its tree (oqvr-image, oqvr-apps)."
LICENSE = "GPL-3.0-or-later"

inherit image

# No init, kernel or login: it is never booted.
IMAGE_INSTALL = "packagegroup-oqvr-apps"
IMAGE_FEATURES = "package-management"
IMAGE_LINGUAS = ""
IMAGE_FSTYPES = "squashfs"
# Every account locked.
inherit extrausers
EXTRA_USERS_PARAMS = "usermod -p '*' root;"

# Units belong to the root image, which decides what an application may touch: neither systemd nor a unit of ours belongs
# here. The units of other projects' packages (D-Bus, PipeWire) stay unread: no systemd runs in this root.
check_no_units() {
	[ ! -e ${IMAGE_ROOTFS}${nonarch_libdir}/systemd/systemd ] || bbfatal "systemd in the application root"
	u=$(cd ${IMAGE_ROOTFS} && find . -path '*/systemd/*' -name 'oqvr-*' | LC_ALL=C sort | tr '\n' ' ')
	[ -z "$u" ] || bbfatal "units of ours in the application root: $u"
}
ROOTFS_POSTPROCESS_COMMAND += "check_no_units;"
