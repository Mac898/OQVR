#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
# run.sh KSRC [FRAMES...]: builds the decisions of the GPU's frame clock (drivers/gpu/drm/msm/msm_frame_clock.c) of a
# kernel tree with the series applied, unchanged, against kshim.h, and checks them (test.c). With FRAMES, files of
# "CLIENT COMPOSITOR" GPU times in ms at the top clock, one line a refresh, it plays each through a model of the two
# passes (sim.c) and prints the time at each clock and the late pictures, next to simple_ondemand's.
# Prints one line per check; exits non-zero on any failure.
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
KSRC=${1:?usage: run.sh KSRC [FRAMES...]}
D=$(cd "$KSRC" && pwd)/drivers/gpu/drm/msm
[ -f "$D/msm_frame_clock.c" ] || { echo "run.sh: $KSRC has no msm_frame_clock.c"; exit 1; }
shift
W=$(mktemp -d)
trap 'rm -rf "$W"' EXIT
sed -n 's/^#include <\(.*\)>$/\1/p' "$D/msm_frame_clock.c" "$D/msm_frame_clock.h" | sort -u | while read -r f; do
	mkdir -p "$W/inc/$(dirname "$f")"
	echo '#include "kshim.h"' > "$W/inc/$f"
done
for p in test sim; do
	${CC:-cc} -std=gnu11 -O1 -g -Wall -Wno-sign-compare -fsanitize=address,undefined -fno-sanitize-recover=all \
		-I "$HERE" -I "$W/inc" -I "$D" -o "$W/$p" "$HERE/$p.c" "$D/msm_frame_clock.c" -lm
done
"$W/test"
for f in "$@"; do "$W/sim" "$f"; done
