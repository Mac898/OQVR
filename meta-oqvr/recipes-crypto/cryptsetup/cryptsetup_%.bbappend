# SPDX-License-Identifier: GPL-3.0-or-later
# For the state partition of a start without the app (rootfs/state): LUKS2 with Argon2 and nothing else, without the
# tools for dm-verity and dm-integrity and without udev, whose place in the start is behind it.
PACKAGECONFIG:class-target = "cryptsetup keyring kernel_crypto internal-argon2 blkid openssl"
