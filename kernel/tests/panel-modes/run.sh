#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
# run.sh KSRC: takes the mode table and the backlight strobe arithmetic out of the panel driver of a kernel tree with
# the series applied (drivers/gpu/drm/panel/panel-oculus-hollywood-sharp.c), unchanged, and checks them against the
# vendor kernel's own formulas (test.c), and the display driver's rule for a new rate with the panel on. Exits non-zero on any failure.
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
SRC=${1:?usage: run.sh KSRC}/drivers/gpu/drm/panel/panel-oculus-hollywood-sharp.c
CRTC=$1/drivers/gpu/drm/msm/disp/dpu1/dpu_crtc.c
for f in "$SRC" "$CRTC"; do [ -f "$f" ] || { echo "run.sh: no $f"; exit 1; }; done
W=$(mktemp -d)
trap 'rm -rf "$W"' EXIT
{
	sed -n '/^#define HOLLYWOOD_BL_/p' "$SRC"
	sed -n '/^#define HOLLYWOOD_HTOTAL/,/^};/p' "$SRC"
	sed -n '/^static void hollywood_bl_payload/,/^}/p' "$SRC"
	sed -n '/^static bool dpu_crtc_only_porch_differs/,/^}/p' "$CRTC"
} > "$W/driver.h"
grep -q 'hollywood_modes\[\]' "$W/driver.h" || { echo "run.sh: no mode table in $SRC"; exit 1; }
${CC:-cc} -std=gnu11 -O1 -g -Wall -Wextra -Wno-sign-compare -fsanitize=address,undefined -fno-sanitize-recover=all \
	-I "$W" -o "$W/panel-modes" "$HERE/test.c"
"$W/panel-modes"
