# SPDX-License-Identifier: GPL-3.0-or-later
SUMMARY = "Init split prototype (qemu): the stage-2 root under systemd with every service unit and stand-ins"
LICENSE = "GPL-3.0-or-later"
inherit core-image features_check
REQUIRED_DISTRO_FEATURES = "systemd"
IMAGE_INSTALL = "packagegroup-core-boot oqvr-units oqvr-proto-services dbus bluez5 pipewire wireplumber"
IMAGE_FEATURES = ""
IMAGE_LINGUAS = ""
IMAGE_FSTYPES = "squashfs"
SYSTEMD_DEFAULT_TARGET = "oqvr-stage2.target"
inherit extrausers
EXTRA_USERS_PARAMS = "usermod -p '*' root;"
