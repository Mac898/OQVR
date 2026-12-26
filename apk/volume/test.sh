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
out=$(OQVR_TEST_ROOT=$R "$V" probe 2>&1 || true)
echo "$out" | grep -qx 'OQVR_VOLUME_FACT volume none' && ! echo "$out" | grep -q '^OQVR_VOLUME_FACT volume_size ' &&
	printf '%-64s ok\n' "probe's fact: no volume" ||
	{ printf '%-64s FAIL\n' "probe's fact: no volume"; echo "$out"; fails=$((fails + 1)); }
[ ! -e "$R/data/misc/oqvr" ] && printf '%-64s ok\n' "probe makes nothing" ||
	{ printf '%-64s FAIL\n' "probe makes nothing"; fails=$((fails + 1)); }
want 1 "create refuses an odd size" "$V" create 65
want 1 "create refuses less than 64 MiB" "$V" create 62
MAX=$(($(sed -n 's/^#define VOL_MAX_BYTES[^0-9]*(\([0-9]*\)ull << 30)$/\1/p' "$HERE/volume.h") * 1024))
want 1 "create refuses more than the most" "$V" create $((MAX + 2))
want 1 "create refuses a size that wraps in bytes" "$V" create 17592186044480
out=$(OQVR_TEST_ROOT=$R OQVR_TEST_FREE_BYTES=0 OQVR_TEST_TOTAL_BYTES=0 "$V" create $MAX 2>&1 || true)
echo "$out" | grep -q '^OQVR_VOLUME stop not enough free space: ' && printf '%-64s ok\n' "the most is a size it takes" ||
	{ printf '%-64s FAIL\n' "the most is a size it takes"; echo "$out"; fails=$((fails + 1)); }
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
	echo "$out" | grep -qx 'OQVR_VOLUME_FACT volume there' &&
	echo "$out" | grep -qx 'OQVR_VOLUME_FACT volume_size 67108864' &&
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
# A followed create (an app that shows its progress) and the numbers `state` gives it
ok() {	# ok WHAT CMD...: CMD succeeds
	what=$1; shift
	if "$@"; then printf '%-64s ok\n' "$what"; else printf '%-64s FAIL\n' "$what"; fails=$((fails + 1)); fi
}
facts() { OQVR_TEST_ROOT=$R "$@" 2>&1 | sed -n 's/^OQVR_VOLUME_FACT //p'; }
fact() { printf '%s\n' "$F" | grep -qx "$1"; }
F=$(facts env OQVR_TEST_FREE_BYTES=$((50 * G)) OQVR_TEST_TOTAL_BYTES=$((100 * G)) "$V" state)
ok "state: none, nothing unfinished" fact "volume none"
ok "state: the free bytes" fact "free $((50 * G))"
ok "state: a tenth must stay free" fact "keep $((10 * G))"
ok "state: nothing unfinished" fact "unfinished none"
F=$(facts env OQVR_TEST_FREE_BYTES=$((8 * G)) OQVR_TEST_TOTAL_BYTES=$((20 * G)) "$V" state)
ok "state: at least 4 GiB must stay free" fact "keep $((4 * G))"
[ ! -e "$R/data/misc/oqvr" ] && printf '%-64s ok\n' "state makes nothing" ||
	{ printf '%-64s FAIL\n' "state makes nothing"; fails=$((fails + 1)); }
# Killed part-way: only the temporary file is left, its lock gone; the next create starts again
OQVR_TEST_ROOT=$R "$V" create 1024 follow > "$W/killed.out" 2>&1 &
pid=$!
n=0
until grep -q '^OQVR_VOLUME_FACT written ' "$W/killed.out" || [ $n -ge 500 ]; do sleep 0.01; n=$((n + 1)); done
kill -9 $pid
wait $pid 2>/dev/null || true
ok "a killed create leaves no volume" [ ! -e "$IMG" ]
ok "a killed create leaves its temporary file" [ -s "$TMP" ]
F=$(facts "$V" state)
ok "state: a leftover, not a running create" fact "unfinished leftover"
ok "state: no volume beside the leftover" fact "volume none"
ok "state: what the leftover holds" fact "reclaim $(($(stat -c %b "$TMP") * 512))"
# While another create holds the lock (flock stands in for it): refused, its file untouched
F=$(flock "$R/data/misc/oqvr" env OQVR_TEST_ROOT="$R" "$V" state | sed -n 's/^OQVR_VOLUME_FACT //p')
ok "state: a create that is still running" fact "unfinished running"
want 1 "a second followed create is refused" flock "$R/data/misc/oqvr" "$V" create 64 follow
ok "the running create's file is untouched" [ -s "$TMP" ]
want 1 "a delete is refused meanwhile" flock "$R/data/misc/oqvr" "$V" delete
ok "that create's file is still there" [ -s "$TMP" ]
F=$(facts "$V" create 256 follow)
ok "the next create says how much it writes" fact "groups 128"
ok "its progress starts" fact "written 0"
ok "its progress goes on" fact "written 64"
ok "its progress ends" fact "written 128"
ok "the leftover is gone, the volume there" [ ! -e "$TMP" -a "$(stat -c %s "$IMG")" = 268435456 ]
want 0 "check passes after it" "$V" check
F=$(facts "$V" state)
ok "state: the volume's size" fact "volume_size 268435456"
want 0 "delete" "$V" delete
# The read-only add-on image: import of the pushed image and its sha256 file, check, delete
want 0 "delete (clean start)" "$V" delete
mkdir -p "$R/data/local/tmp"
SRC=$R/data/local/tmp/oqvr-addon.sqfs
AIMG=$R/data/misc/oqvr/addon.sqfs
want 1 "addon-check without an image stops" "$V" addon-check
want 1 "addon-import without a pushed sha256 file stops" "$V" addon-import
{ printf 'hsqs'; head -c 200000 /dev/urandom; } > "$SRC"
sha256sum "$SRC" | sed 's#  .*#  oqvr-addon.sqfs#' > "$SRC.sha256"
cp "$SRC" "$W/addon.copy"
printf '%064d  oqvr-addon.sqfs\n' 0 > "$W/wrong.sha256"
cp "$SRC.sha256" "$W/right.sha256"
cp "$W/wrong.sha256" "$SRC.sha256"
want 1 "addon-import refuses a sha256 that does not match" "$V" addon-import
[ ! -e "$AIMG" ] && [ ! -e "$R/data/misc/oqvr/addon.new" ] && [ -e "$SRC" ] &&
	printf '%-64s ok
' "no image, no temporary file, the pushed file kept" ||
	{ printf '%-64s FAIL
' "no image, no temporary file, the pushed file kept"; fails=$((fails + 1)); }
cp "$W/right.sha256" "$SRC.sha256"
want 1 "addon-import is refused while another one runs" flock "$R/data/misc/oqvr" "$V" addon-import
out=$(OQVR_TEST_ROOT=$R "$V" addon-import 2>&1 || true)
want_sha=$(cut -c 1-64 "$W/right.sha256")
echo "$out" | grep -qx 'OQVR_VOLUME_END 0' && echo "$out" | grep -qx "OQVR_VOLUME_FACT addon_sha256 $want_sha" &&
	echo "$out" | grep -qx "OQVR_VOLUME_FACT addon_size 200004" && cmp -s "$AIMG" "$W/addon.copy" &&
	[ ! -e "$SRC" ] && [ ! -e "$SRC.sha256" ] && [ "$(stat -c %a "$AIMG")" = 600 ] &&
	printf '%-64s ok
' "addon-import copies, checks and removes the pushed files" ||
	{ printf '%-64s FAIL
' "addon-import copies, checks and removes the pushed files"; echo "$out"; fails=$((fails + 1)); }
cp "$W/addon.copy" "$SRC"
cp "$W/right.sha256" "$SRC.sha256"
want 1 "addon-import refuses a second image" "$V" addon-import
want 0 "addon-check passes" "$V" addon-check
want 0 "create 64 MiB beside the image" "$V" create 64
want 0 "check passes beside the image" "$V" check
want 0 "addon-delete" "$V" addon-delete
[ ! -e "$AIMG" ] && [ -e "$IMG" ] && printf '%-64s ok
' "the image gone, the volume kept" ||
	{ printf '%-64s FAIL
' "the image gone, the volume kept"; fails=$((fails + 1)); }
want 0 "delete" "$V" delete
{ printf 'nope'; head -c 8192 /dev/zero; } > "$SRC"
sha256sum "$SRC" | cut -c 1-64 > "$SRC.sha256"
want 1 "addon-import refuses a file that is not a squashfs" "$V" addon-import
[ ! -e "$AIMG" ] && [ ! -e "$R/data/misc/oqvr/addon.new" ] && printf '%-64s ok
' "nothing left of it" ||
	{ printf '%-64s FAIL
' "nothing left of it"; fails=$((fails + 1)); }
mkdir -p "$R/data/misc/oqvr"
head -c 8192 /dev/zero > "$AIMG"
want 1 "addon-delete refuses a file that is not a squashfs" "$V" addon-delete
[ -e "$AIMG" ] && printf '%-64s ok
' "that file is kept" || { printf '%-64s FAIL
' "that file is kept"; fails=$((fails + 1)); }
rm -f "$AIMG"
echo "volume CLI: $([ $fails = 0 ] && echo PASS || echo FAIL) ($fails failed)"
[ $fails = 0 ]
