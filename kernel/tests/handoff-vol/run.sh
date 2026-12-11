#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
# run.sh KSRC: builds and runs the host test of the handoff consumer's volume checks against a kernel tree with the
# series applied (its drivers/misc/quest2-handoff-vol.h) and the app's volume format (apk/volume/volume.h).
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
KSRC=${1:?usage: run.sh KSRC}
W=$(mktemp -d)
trap 'rm -rf "$W"' EXIT
${CC:-cc} -O2 -Wall -Wextra -Wno-unused-parameter -I "$HERE/../../../apk/volume" -I "$KSRC/drivers/misc" \
	-o "$W/test" "$HERE/test.c"
"$W/test"
