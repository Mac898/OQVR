#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
# run.sh KSRC: builds the sleep guard (drivers/misc/quest2-sleep-guard.c) and its KUnit cases of a kernel tree with the
# series applied, unchanged, against the userspace stand-ins in kshim.h, and runs under ASan and UBSan the cases and a
# simulated headset (sim.c): whole suspends with random faults, and after every step what must never happen: asleep
# with charging on, a cable in, no alarm ahead or the battery near a limit; awake with anything left changed; or
# asleep past the alarm with neither the watchdog nor the guard ending it. Exits non-zero on any failure.
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
KSRC=${1:?usage: run.sh KSRC}
KSRC=$(cd "$KSRC" && pwd)
[ -f "$KSRC/drivers/misc/quest2-sleep-guard.c" ] ||
	{ echo "run.sh: $KSRC has no sleep guard (a tree with the series applied?)"; exit 1; }
W=$(mktemp -d)
trap 'rm -rf "$W"' EXIT
S=$W/shim
mkdir -p "$S/linux" "$S/kunit"
cp "$HERE/kshim.h" "$S/kshim.h"
for f in $(sed -n 's/^#include <linux\/\(.*\)\.h>$/\1/p' "$KSRC"/drivers/misc/quest2-sleep-guard*.[ch] \
	"$KSRC/include/linux/quest2-sleep.h" | sort -u); do
	# libc's own errno.h needs the real one
	[ "$f" = errno ] || echo '#include "../kshim.h"' > "$S/linux/$f.h"
done
echo '#include "../kshim.h"' > "$S/kunit/test.h"
# The real one, as the kernel config with the guard and the charger driver sees it
{ echo '#define IS_ENABLED(x) 1'; cat "$KSRC/include/linux/quest2-sleep.h"; } > "$S/linux/quest2-sleep.h"
${CC:-cc} -std=gnu11 -O1 -g -Wall -Wextra -Wno-unused-parameter -Wno-sign-compare -Wno-missing-field-initializers \
	-fsanitize=address,undefined -fno-sanitize-recover=all -I "$S" -I "$KSRC/drivers/misc" -o "$W/t" \
	"$HERE/sim.c" "$KSRC/drivers/misc/quest2-sleep-guard-test.c" "$KSRC/drivers/misc/quest2-sleep-guard.c"
"$W/t" "${2:-1}"
"$W/t" latch 0
"$W/t" latch 1
"$W/t" latch 2
