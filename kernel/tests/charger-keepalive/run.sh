#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
# run.sh KSRC: builds the whole charger driver (drivers/misc/quest2-charger-status.c) of a kernel tree with the series
# applied, unchanged, against the stand-ins in kshim.h and the simulated PMIC in test.c, and runs every stop, pause
# and resume of its keepalive under ASan and UBSan. ../charger-guard runs its decisions' own KUnit cases.
# Prints one line per check and a summary; exits non-zero on any failure.
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
KSRC=${1:?usage: run.sh KSRC}
D=$(cd "$KSRC" && pwd)/drivers/misc
[ -f "$D/quest2-charger-status.c" ] || { echo "run.sh: $KSRC has no quest2-charger-status.c"; exit 1; }
W=$(mktemp -d)
trap 'rm -rf "$W"' EXIT
sed -n 's/^#include <\(.*\)>$/\1/p' "$D/quest2-charger-status.c" "$D/quest2-charger-guard.h" | sort -u |
while read -r f; do
	mkdir -p "$W/inc/$(dirname "$f")"
	echo '#include "kshim.h"' > "$W/inc/$f"
done
${CC:-cc} -std=gnu11 -O1 -g -Wall -Wno-unused -Wno-format -Wno-stringop-truncation \
	-fsanitize=address,undefined -fno-sanitize-recover=all \
	-I "$HERE" -I "$W/inc" -I "$D" -o "$W/test" "$HERE/test.c"
"$W/test"
