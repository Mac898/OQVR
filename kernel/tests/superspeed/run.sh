#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
# run.sh KSRC: takes the USB driver's way to SuperSpeed and back out of a kernel tree with the series applied, unchanged,
# and runs it on a simulated port, plug and PC (test.c). First: every register the drivers name is mapped (regs.py,
# needs cpp and dtc). Exits non-zero on any failure.
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
K=${1:?usage: run.sh KSRC}
GLUE=$K/drivers/usb/dwc3/dwc3-qcom-legacy.c
[ -f "$GLUE" ] || { echo "run.sh: no $GLUE"; exit 1; }
python3 -I "$HERE/regs.py" "$K"
W=$(mktemp -d)
trap 'rm -rf "$W"' EXIT

# upto FILE FIRST LAST: from the line that matches FIRST to the end of the definition whose first line matches LAST
upto() {
	awk -v a="$2" -v b="$3" '$0 ~ a { p = 1 } p { print } p && $0 ~ b { q = 1 } q && /^};?$/ { exit }' "$1"
}
upto "$GLUE" '^struct dwc3_qcom_ss [{]' '^struct dwc3_qcom_ss [{]' > "$W/state.h"
upto "$GLUE" '^#define TYPEC_CC_ATTACHED' '^static int dwc3_qcom_ss_set' > "$W/glue.h"
for f in state glue; do [ -s "$W/$f.h" ] || { echo "run.sh: nothing found for $f"; exit 1; }; done
${CC:-cc} -std=gnu11 -O1 -g -Wall -Wextra -Wno-sign-compare -Wno-unused-parameter \
	-fsanitize=address,undefined -fno-sanitize-recover=all -I "$W" -o "$W/superspeed" "$HERE/test.c"
"$W/superspeed"
