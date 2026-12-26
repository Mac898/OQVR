#!/usr/bin/env bash
# Userspace-from-APK handoff: device pre-checks and loader parameters.
#
# Usage: handoff-prepare.sh <qkx-manifest.json>
#
# Reads the host manifest written by apk/build-userspace-apk.py, checks that
# the package is installed on the headset as a plain (non-incremental) f2fs
# install whose files match the manifest, pushes the manifest to
# /data/local/tmp/qkx-manifest.json and prints the loader parameters on
# stdout:
#   handoff=1 apk_package=... apk=...,... apk_ino=... apk_size=... apk_manifest=...
# Diagnostics go to stderr. Exit status is non-zero on any refusal.
#
# These checks are advisory; the loader re-checks every property that matters
# (fs type, verity, inline data, inode, size, fscrypt policy) before it reads
# the key. Nothing here writes anything but the manifest under /data/local/tmp.
#
# Env: QKX_ADB_ROOT=1 (root adb shell instead of su -c),
#      QKX_HANDOFF_SKIP_SHA=1 (skip the on-device SHA-256 of each APK).
set -euo pipefail
MANIFEST=${1:?usage: handoff-prepare.sh <qkx-manifest.json>}
T=/data/local/tmp
dsh() {
	if [ "${QKX_ADB_ROOT:-0}" = 1 ]; then
		adb shell "$1"
	else
		adb shell "su -c '$1'"
	fi
}
die() { echo "handoff-prepare: $*" >&2; exit 1; }
log() { echo "handoff-prepare: $*" >&2; }

[ -f "$MANIFEST" ] || die "no manifest $MANIFEST"
# package, versionCode, then one "name size sha256" line per APK file.
INFO=$(python3 -I - "$MANIFEST" <<'EOF'
import json, re, sys
m = json.load(open(sys.argv[1]))
if m.get('format') != 'qkx-apk-manifest' or m.get('version') != 1:
    sys.exit('unsupported manifest format/version')
pkg = m['package']
if not re.fullmatch(r'[A-Za-z][A-Za-z0-9_]*(\.[A-Za-z0-9_]+)+', pkg):
    sys.exit('bad package name')
print(pkg, int(m['versionCode']))
for f in m['apks']:
    if not re.fullmatch(r'base\.apk|split_[A-Za-z0-9_.]+\.apk', f['name']):
        sys.exit('bad apk name %r' % f['name'])
    if not re.fullmatch(r'[0-9a-f]{64}', f['sha256']):
        sys.exit('bad sha256')
    print(f['name'], int(f['size']), f['sha256'])
EOF
) || die "manifest rejected"
read -r PKG VCODE <<<"$(head -1 <<<"$INFO")"
log "package $PKG versionCode $VCODE"

[ "$(adb shell getprop sys.boot_completed | tr -d '\r')" = 1 ] || die "Android has not finished booting"
# vdc returns needsCheckpoint as its exit status (0 = no checkpoint pending) and
# prints only a log line, so test the status.
CP=$(dsh "vdc checkpoint needsCheckpoint >/dev/null 2>&1; echo VDC_RC=\$?" | tr -d '\r' | sed -n 's/^VDC_RC=//p')
[ "$CP" = 0 ] || die "userdata checkpoint pending or unknown (vdc status '$CP'); finish the OTA boot first"

DUMP=$(adb shell dumpsys package "$PKG" | tr -d '\r')
grep -qE "versionCode=$VCODE( |\$)" <<<"$DUMP" ||
	die "installed versionCode differs from the manifest ($(grep -m1 -o 'versionCode=[0-9]*' <<<"$DUMP" || echo none))"
if grep -qiE 'isIncremental=true|incremental.*(loading|progress)' <<<"$DUMP"; then
	die "package is installed incrementally; reinstall with: adb install --no-incremental"
fi

PATHS=$(adb shell pm path "$PKG" | tr -d '\r' | sed -n 's/^package://p')
[ -n "$PATHS" ] || die "package $PKG is not installed"

APK= INO= SIZE=
while read -r NAME MSIZE MSHA; do
	DP=$(grep -E "/$NAME\$" <<<"$PATHS" | head -1)
	[ -n "$DP" ] || die "$NAME not installed (pm path: $(tr '\n' ' ' <<<"$PATHS"))"
	[[ "$DP" =~ ^/data/app/~~[A-Za-z0-9_=-]+/${PKG//./\\.}-[A-Za-z0-9_=-]+/$NAME$ ]] ||
		die "unexpected install path $DP"
	FS=$(dsh "stat -f -c %T ${DP%/*}" | tr -d '\r')
	[ "$FS" = f2fs ] || die "$DP is on '$FS', not f2fs (incremental or adopted storage?)"
	read -r DINO DSIZE <<<"$(dsh "stat -c '%i %s' $DP" | tr -d '\r')"
	[ "$DSIZE" = "$MSIZE" ] || die "$NAME size $DSIZE != manifest $MSIZE"
	if [ "${QKX_HANDOFF_SKIP_SHA:-0}" != 1 ]; then
		DSHA=$(dsh "sha256sum $DP" | awk '{print $1}' | tr -d '\r')
		[ "$DSHA" = "$MSHA" ] || die "$NAME SHA-256 on device differs from the manifest"
	fi
	[ "$DINO" -lt $((1 << 29)) ] || die "$NAME inode $DINO too large for the dm-crypt IV scheme"
	log "$NAME ino=$DINO size=$DSIZE ok"
	APK=${APK:+$APK,}$DP; INO=${INO:+$INO,}$DINO; SIZE=${SIZE:+$SIZE,}$DSIZE
done < <(tail -n +2 <<<"$INFO")

adb push "$MANIFEST" $T/qkx-manifest.json >/dev/null
dsh "chmod 0644 $T/qkx-manifest.json"
[ "$(md5sum < "$MANIFEST" | cut -d' ' -f1)" = "$(dsh "md5sum $T/qkx-manifest.json" | awk '{print $1}')" ] ||
	die "manifest push hash mismatch"
echo "handoff=1 apk_package=$PKG apk=$APK apk_ino=$INO apk_size=$SIZE apk_manifest=$T/qkx-manifest.json"
