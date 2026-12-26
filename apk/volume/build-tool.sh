#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# build-tool.sh OUT: the read-write volume's tool (oqvr-volume.c), static for the headset's arm64 Android, as the APK
# carries it (assets/oqvr/bin/oqvr-volume.bin). Runs in the APK's container with this recipe at /recipe: by
# in-container.sh for the APK, and by check-tool.sh to rebuild it for the comparison. One compile line for both.
set -eu
aarch64-linux-gnu-gcc -std=gnu11 -O2 -Wall -Wextra -Werror -static -s -Wl,--build-id=none \
	-o "$1" /recipe/volume/oqvr-volume.c
