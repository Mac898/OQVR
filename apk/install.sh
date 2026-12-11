#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# install.sh: install the open-quest-vr APK on the headset with adb and check that what Android installed is this file.
#
#   apk/install.sh [--replace] open-quest-vr.apk
#
# Runs `adb install --no-incremental -r` (the userdata handoff needs a plain, complete install), then reads back
# what the package manager installed: `pm path` names exactly one base.apk, its sha256 on the headset equals the
# file's, the versionCode equals the APK's (from its build's handoff-manifest.json when one lies beside it) and the
# install is not incremental. Exit 0 only when all of that holds.
#
# An APK signed with another key (a test build vs a release) cannot replace the installed one: Android refuses the
# update. --replace then uninstalls the installed app first, which also deletes its data (the root password hash, the
# Wi-Fi key, the options): set them again in the app afterwards. Without --replace nothing is uninstalled.
# The package is the APK's own (its compiled manifest, read by check_apk.py): a development build
# (org.openquestvr.userspace.dev) installs beside the release, and --replace only ever uninstalls that package.
# Needs: adb, python3 and one headset connected with USB debugging allowed. Writes nothing on the headset except through
# Android's package manager.
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
REPLACE=
[ "${1:-}" = --replace ] && { REPLACE=1; shift; }
APK=${1:?usage: install.sh [--replace] APK}
[ -f "$APK" ] || { echo "install.sh: no file $APK"; exit 1; }
ADB=${ADB:-adb}
die() { echo "install.sh: $*" >&2; exit 1; }
PKG=$(python3 -I "$HERE/check_apk.py" "$APK" --print-package) || die "cannot read the APK's package: $PKG"
case $PKG in *[!a-z0-9_.]*) die "the APK's package is not a package name" ;; esac
echo "$PKG" | grep -Eqx '[a-z][a-z0-9_]*(\.[a-z0-9_]+)+' || die "the APK's package $PKG is not a package name"

[ "$($ADB get-state 2>/dev/null)" = device ] || die "no headset (adb get-state is not 'device')"
want=$(sha256sum "$APK" | cut -d' ' -f1)
size=$(wc -c < "$APK" | tr -d ' ')
vcode=
m=$(dirname "$APK")/handoff-manifest.json
[ -f "$m" ] && vcode=$(sed -n 's/^ *"versionCode": *\([0-9][0-9]*\),*$/\1/p' "$m" | head -n 1)

if [ -n "$REPLACE" ] && [ -n "$($ADB shell pm path "$PKG" 2>/dev/null | tr -d '\r')" ]; then
	echo "install.sh: --replace: uninstalling the installed $PKG (its settings are deleted)"
	$ADB uninstall "$PKG" > /dev/null || die "uninstall failed"
fi
out=$($ADB install --no-incremental -r "$APK" 2>&1) || true
case $out in
*Success*) ;;
*INSTALL_FAILED_UPDATE_INCOMPATIBLE* | *signatures*)
	die "the installed app is signed with another key; run again with --replace (deletes the app's settings), or uninstall it: adb uninstall $PKG" ;;
*) die "adb install failed: $(echo "$out" | tail -n 1)" ;;
esac

paths=$($ADB shell pm path "$PKG" | tr -d '\r' | sed -n 's/^package://p')
[ "$(echo "$paths" | grep -c .)" = 1 ] || die "pm path does not name exactly one file: $paths"
echo "$paths" | grep -Eq "^/data/app/.*/base\.apk$" || die "unexpected install path $paths"
got=$($ADB shell sha256sum "$paths" | tr -d '\r' | cut -d' ' -f1)
[ "$got" = "$want" ] || die "the installed base.apk (sha256 $got) is not $APK ($want)"
gotsize=$($ADB shell stat -c %s "$paths" | tr -d '\r')
[ "$gotsize" = "$size" ] || die "the installed base.apk is $gotsize bytes, the file $size"
dump=$($ADB shell dumpsys package "$PKG" | tr -d '\r')
echo "$dump" | grep -q 'isIncremental=true' && die "installed incrementally"
if [ -n "$vcode" ]; then
	echo "$dump" | grep -Eq "versionCode=$vcode( |\$)" || die "the installed versionCode is not $vcode"
fi
echo "install.sh: OK $PKG installed at $paths, sha256 $want${vcode:+, versionCode $vcode}"
