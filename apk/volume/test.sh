#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# test.sh: host tests of the volume tool. Builds test.c and oqvr-volume with the host compiler into a temporary
# directory and runs them; the end-to-end part uses oqvr-volume's test mode (OQVR_TEST_ROOT: a directory holding the
# file OQVR_TEST_ROOT, no root, no f2fs pin) on a 64 MiB file in that directory. Never touches a device.
#
#   volume/test.sh [WORKDIR]     WORKDIR default: a new directory from mktemp -d (removed at the end)
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
CC=${CC:-cc}
if [ -n "${1:-}" ]; then W=$1; mkdir -p "$W"; KEEP=1; else W=$(mktemp -d); KEEP=; fi
trap '[ -n "$KEEP" ] || rm -rf "$W"' EXIT
$CC -O2 -Wall -Wextra -o "$W/volume-test" "$HERE/test.c"
$CC -O2 -Wall -Wextra -o "$W/oqvr-volume" "$HERE/oqvr-volume.c"
"$W/volume-test"

R=$W/root
rm -rf "$R"
mkdir -p "$R/data/misc"
: > "$R/OQVR_TEST_ROOT"
fails=0
want() {	# want RC WHAT CMD...: run CMD, expect OQVR_VOLUME_END RC
	rc=$1; what=$2; shift 2
	out=$(OQVR_TEST_ROOT=$R "$@" 2>&1 || true)
	if echo "$out" | grep -qx "OQVR_VOLUME_END $rc"; then
		printf '%-64s ok\n' "$what"
	else
		printf '%-64s FAIL\n' "$what"; echo "$out" | sed 's/^/    /'; fails=$((fails + 1))
	fi
}
V=$W/oqvr-volume
IMG=$R/data/misc/oqvr/rw-volume.img
want 1 "check without a volume stops" "$V" check
want 0 "probe before any create" "$V" probe
[ ! -e "$R/data/misc/oqvr" ] && printf '%-64s ok\n' "probe makes nothing" ||
	{ printf '%-64s FAIL\n' "probe makes nothing"; fails=$((fails + 1)); }
want 1 "create refuses an odd size" "$V" create 65
want 1 "create refuses less than 64 MiB" "$V" create 62
# Free space: the larger of 4 GiB and a tenth of userdata must stay free after the volume
G=1073741824
want 1 "create refuses: 4 GiB + 63 MiB free of 10 GiB" env OQVR_TEST_FREE_BYTES=$((4 * G + 63 * 1048576)) \
	OQVR_TEST_TOTAL_BYTES=$((10 * G)) "$V" create 64
want 1 "create refuses: 10 % of 100 GiB not left" env OQVR_TEST_FREE_BYTES=$((10 * G + 32 * 1048576)) \
	OQVR_TEST_TOTAL_BYTES=$((100 * G)) "$V" create 64
out=$(OQVR_TEST_ROOT=$R OQVR_TEST_FREE_BYTES=$((G)) OQVR_TEST_TOTAL_BYTES=$((10 * G)) "$V" create 64 2>&1 || true)
echo "$out" | grep -q '^OQVR_VOLUME stop not enough free space: 1024 MiB free, the volume needs 64 MiB and 4096 MiB must stay free$' &&
	[ ! -e "$R/data/misc/oqvr/rw-volume.new" ] && printf '%-64s ok\n' "the stop line names the numbers, no file left" ||
	{ printf '%-64s FAIL\n' "the stop line names the numbers, no file left"; echo "$out"; fails=$((fails + 1)); }
want 0 "create 64 MiB with exactly 4 GiB left of 10 GiB" env OQVR_TEST_FREE_BYTES=$((4 * G + 64 * 1048576)) \
	OQVR_TEST_TOTAL_BYTES=$((10 * G)) "$V" create 64
want 0 "delete" "$V" delete
want 0 "create 64 MiB" "$V" create 64
want 1 "create refuses a second volume" "$V" create 64
want 0 "check passes" "$V" check
out=$(OQVR_TEST_ROOT=$R "$V" probe 2>&1 || true)
echo "$out" | grep -qx 'OQVR_VOLUME info volume: there (check reads it)' && echo "$out" | grep -qx 'OQVR_VOLUME_END 0' &&
	printf '%-64s ok\n' "probe sees the volume" ||
	{ printf '%-64s FAIL\n' "probe sees the volume"; echo "$out"; fails=$((fails + 1)); }
[ "$(stat -c %s "$IMG")" = 67108864 ] && printf '%-64s ok\n' "size is 64 MiB" ||
	{ printf '%-64s FAIL\n' "size is 64 MiB"; fails=$((fails + 1)); }
# One byte of group 17's last canary changed (python, in place, on the test file only)
python3 -I -c 'import sys; f=open(sys.argv[1],"r+b"); o=18*2097152-4096+20; f.seek(o); b=f.read(1); f.seek(o); f.write(bytes([b[0]^1]))' "$IMG"
want 1 "check stops on a changed canary" "$V" check
python3 -I -c 'import sys; f=open(sys.argv[1],"r+b"); o=18*2097152-4096+20; f.seek(o); b=f.read(1); f.seek(o); f.write(bytes([b[0]^1]))' "$IMG"
want 0 "check passes again once restored" "$V" check
# Ordinary data between canaries is the filesystem's and does not matter
python3 -I -c 'import sys; f=open(sys.argv[1],"r+b"); f.seek(2097152*3+8192); f.write(b"data"*1024)' "$IMG"
want 0 "data blocks are free to change" "$V" check
want 0 "delete" "$V" delete
[ ! -e "$IMG" ] && printf '%-64s ok\n' "file gone" || { printf '%-64s FAIL\n' "file gone"; fails=$((fails + 1)); }
mkdir -p "$R/data/misc/oqvr"
head -c 67108864 /dev/zero > "$IMG"
want 1 "delete refuses a file without a canary" "$V" delete
[ -e "$IMG" ] && printf '%-64s ok\n' "that file is kept" || { printf '%-64s FAIL\n' "that file is kept"; fails=$((fails + 1)); }
rm -f "$IMG"
# An interrupted create leaves only the temporary file: create replaces it, delete removes it
TMP=$R/data/misc/oqvr/rw-volume.new
head -c 4096 /dev/zero > "$TMP"
want 0 "create replaces an unfinished create" "$V" create 64
[ ! -e "$TMP" ] && [ -e "$IMG" ] && printf '%-64s ok\n' "only the volume is left" ||
	{ printf '%-64s FAIL\n' "only the volume is left"; fails=$((fails + 1)); }
want 0 "delete" "$V" delete
mkdir -p "$R/data/misc/oqvr"
head -c 4096 /dev/zero > "$TMP"
want 0 "delete removes an unfinished create" "$V" delete
[ ! -e "$TMP" ] && printf '%-64s ok\n' "temporary file gone" ||
	{ printf '%-64s FAIL\n' "temporary file gone"; fails=$((fails + 1)); }
echo "volume CLI: $([ $fails = 0 ] && echo PASS || echo FAIL) ($fails failed)"
[ $fails = 0 ]
