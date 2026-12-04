#!/system/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# launch.sh: the root half of the app's Launch. The app (MainActivity, Launcher) runs it through Magisk's su:
#
#   su -c "sh <files>/bin/launch.sh check   <work>"    read-only checks (and the loader map); changes nothing
#   su -c "sh <files>/bin/launch.sh prepare <work>"    the checks again, the loader's self-check, Android Wi-Fi off,
#                                                      the quiesce, the boot files copied out of the installed APK,
#                                                      the secure ION ranges
#   su -c "sh <files>/bin/launch.sh jump    <work>"    the app-made files staged, the loader's self-check once more,
#                                                      the display off, the loader
#   su -c "sh <files>/bin/launch.sh cleanup [wifi-on]"  the staged files removed, the wake lock dropped, Android Wi-Fi
#                                                      turned back on if asked (after a launch that did not happen,
#                                                      and after the return to Android)
#
# <work> is the app's own directory for one launch. The app writes <work>/plan:
#   apk PATH                  the installed base.apk the app runs from (must equal `pm path`)
#   entries OFF LEN           assets/oqvr/boot/entries.txt in that APK (the boot files' lengths and sha256)
#   file ASSET OFF            each boot file's offset in the APK (its length and sha256 come from entries.txt),
#                             including the loader map oqvr/boot/loaders.txt and every loader it names
#   wifi_off 1|0              turn Android Wi-Fi off before the launch (the app's option)
# and, before `jump`, the files it made from them: boot.dtb (the APK's DTB with the secure ranges reserved),
# user.gz (the user's settings, a gzip'd cpio padded to the slot entries.txt names), manifest.json (the
# userdata handoff's manifest) and, if the user's firmware and calibration go along, user-files.cpio (the loader's
# extra file), each listed in the plan as `made NAME LEN SHA256`. Before `check` it writes reserved.txt: the APK's
# device tree's fixed reserved-memory regions, which check and prepare compare with the running Android's (a
# difference is a warning, never a stop).
#
# Every line it prints for the app: `OQVR_LAUNCH ok|warn|stop|info STEP TEXT`, `OQVR_FACT KEY VALUE`,
# `OQVR_IONSEC START-END`, and last `OQVR_LAUNCH_END RC`. A stop ends the verb with RC 1 before anything is armed;
# after `prepare` has changed something, a stop also undoes what it can (cleanup) and says what stays.
#
# What it writes: the loader's input files directly under /data/local/tmp (the only place the loader opens them;
# root, 0600, removed by cleanup); Android's Wi-Fi setting (off, and back on by cleanup when it was on); runtime
# state that a restart of Android resets (stopped services, a wake lock, the display asleep, loaded modules). Never
# a partition, /system, /vendor, /persist or Magisk's files. The Wi-Fi credential and the password hash in user.gz
# are never printed.
#
# The loader: the APK carries one kexec loader build per Android kernel group and a map (oqvr/boot/loaders.txt) from
# `uname -r` patterns (and optionally the sha256 of /proc/version) to them. The script takes the map's matching
# loaders in order and runs each in its self-check mode (selfcheck_only=1: the loader checks its parameters and this
# kernel, then returns an error with nothing opened, staged or changed; it never stays loaded); the first that
# passes is the one used. No matching loader, or none that passes, is a stop before anything changes.
#
# Android's shell is mksh: its arithmetic is 32-bit, so every address and large number is compared in awk.
# Test mode: with OQVR_TEST_ROOT (a directory holding the file OQVR_TEST_ROOT) every device path is under it.
umask 077
PKG=org.openquestvr.userspace
T=/data/local/tmp
MIN_LEVEL=40                 # battery percent: the launch needs at least this much (Linux charges at most 0.5 A)
MAX_TEMP=420                 # battery temperature in 0.1 C: no launch above 42.0 C
WIN_LO=90000000              # the loader's window (Image, metadata, initramfs, DTB, key page): plain System RAM
WIN_HI=93400000
DTB_MAX=2093056              # the loader's DTB limit with the handoff: 2 MiB - 4 KiB
MANIFEST_MAX=65536
EXTRA_MAX=67108864           # the loader's limit for its extra file (the user's files)
RM=/sys/firmware/devicetree/base/reserved-memory
LOADER_MAP=oqvr/boot/loaders.txt
MAX_CANDIDATES=4             # the most loaders tried on one kernel
UNSUPPORTED="this Quest OS build is not supported yet: report it (on Discord, with the app's report) so a loader can be added"

R=
if [ -n "${OQVR_TEST_ROOT:-}" ]; then
	case $OQVR_TEST_ROOT in /?*) ;; *) echo "launch.sh: bad OQVR_TEST_ROOT" >&2; exit 2 ;; esac
	[ -f "$OQVR_TEST_ROOT/OQVR_TEST_ROOT" ] || { echo "launch.sh: OQVR_TEST_ROOT has no marker file" >&2; exit 2; }
	R=$OQVR_TEST_ROOT
fi
TT=$R$T

say() { echo "OQVR_LAUNCH $1 $2 $3"; }
fact() { echo "OQVR_FACT $1 $2"; }
CHANGED=
WIFI_WAS_ON=0
nogo() {
	say stop "$1" "$2"
	rm -f "$TT/qkx-probe.ko" "$TT/qkx-probe.ko.tmp"
	if [ -n "$CHANGED" ]; then
		undo
		say info undo "staged files removed, wake lock dropped; services stopped for the launch (tracking, cameras) stay stopped until Android restarts"
	fi
	echo "OQVR_LAUNCH_END 1"
	exit 1
}

# --- reading the plan and the APK ------------------------------------------------------------------------------
plan_get() { sed -n "s/^$1 //p" "$WORK/plan" | head -n 1; }
read_plan() {
	[ -f "$WORK/plan" ] || nogo plan "no plan in $WORK"
	PLAN_APK=$(plan_get apk)
	set -- $(plan_get entries)
	ENT_OFF=${1:-} ENT_LEN=${2:-}
	case $ENT_OFF$ENT_LEN in '' | *[!0-9]*) nogo plan "no entries line" ;; esac
	WIFI_OFF=$(plan_get wifi_off)
}

# The bytes of LEN at OFF of the installed APK (offsets stay below 2 GiB: the APK is below 4 GiB and the boot files
# come first).
apk_range() { tail -c +$(($1 + 1)) "$R$APK" | head -c "$2"; }

# entries.txt: `oqvr-boot-entries 1`, `user_slot N`, then `file ASSET LEN SHA256` lines.
read_entries() {
	ENTRIES=$(apk_range "$ENT_OFF" "$ENT_LEN") || nogo entries "cannot read the APK"
	[ "$(echo "$ENTRIES" | head -n 1)" = "oqvr-boot-entries 1" ] || nogo entries "entries.txt not found at the plan's offset"
	USER_SLOT=$(echo "$ENTRIES" | sed -n 's/^user_slot \([0-9][0-9]*\)$/\1/p')
	[ -n "$USER_SLOT" ] || nogo entries "entries.txt names no user slot"
}
entry() { echo "$ENTRIES" | awk -v a="$1" '$1 == "file" && $2 == a { print $3, $4; exit }'; }

sha_of() { sha256sum "$1" 2>/dev/null | { read -r s _; echo "$s"; }; }
size_of() { stat -c %s "$1" 2>/dev/null; }

# One boot file out of the APK into /data/local/tmp/DEST, checked against entries.txt.
copy_entry() {
	asset=$1 dest=$2
	off=$(awk -v a="$asset" '$1 == "file" && $2 == a { print $3; exit }' "$WORK/plan")
	set -- $(entry "$asset")
	len=${1:-} sha=${2:-}
	case $off in '' | *[!0-9]*) nogo copy "$asset: no offset in the plan" ;; esac
	[ -n "$len" ] && [ -n "$sha" ] || nogo copy "$asset: not in entries.txt"
	# writes: a loader input file under /data/local/tmp (root, 0600; removed by cleanup)
	apk_range "$off" "$len" > "$TT/$dest.tmp" || nogo copy "$asset: read failed"
	[ "$(sha_of "$TT/$dest.tmp")" = "$sha" ] || { rm -f "$TT/$dest.tmp"; nogo copy "$asset: sha256 differs from entries.txt"; }
	mv "$TT/$dest.tmp" "$TT/$dest" || nogo copy "$asset: mv failed"
}

# --- the loader map and the loader's self-check ----------------------------------------------------------------
# The map out of the APK, checked against entries.txt, then the loaders for this kernel: LOADERS becomes
# `GROUP ASSET SHA256 ...` in the map's order (at most MAX_CANDIDATES), each checked against entries.txt too.
select_loader() {
	off=$(awk -v a="$LOADER_MAP" '$1 == "file" && $2 == a { print $3; exit }' "$WORK/plan")
	set -- $(entry "$LOADER_MAP")
	len=${1:-} sha=${2:-}
	[ -n "$len" ] && [ -n "$sha" ] || nogo loader "no loader map in entries.txt: this APK cannot launch"
	case $off in '' | *[!0-9]*) nogo loader "no loader map in the plan" ;; esac
	[ "$(apk_range "$off" "$len" | sha256sum | { read -r s _; echo "$s"; })" = "$sha" ] ||
		nogo loader "the loader map differs from entries.txt"
	LMAP=$(apk_range "$off" "$len")
	REL=$(uname -r)
	PVSHA=$(sha_of "$R/proc/version")
	LOADERS=$(echo "$LMAP" | awk -v rel="$REL" -v pv="${PVSHA:-none}" -v max="$MAX_CANDIDATES" '
	function hex64(s) { return length(s) == 64 && s !~ /[^0-9a-f]/ }
	function g2re(p,   i, c, r) { r = "^"
		for (i = 1; i <= length(p); i++) { c = substr(p, i, 1); r = r (c == "*" ? ".*" : (c == "." || c == "+") ? "[" c "]" : c) }
		return r "$" }
	NR == 1 { if ($0 != "oqvr-loaders 1") bad = "first line"; next }
	$1 == "group" && NF == 4 && $2 ~ /^[A-Za-z0-9_.-]+$/ && !($2 in asset) && hex64($4) &&
		($3 == "oqvr/boot/quest_kexec.ko" || $3 ~ /^oqvr\/boot\/loaders\/[A-Za-z0-9_.-]+\.ko$/) { asset[$2] = $3; gsha[$2] = $4; next }
	$1 == "kernel" && NF == 4 && $2 ~ /^[A-Za-z0-9._+*-]+$/ && ($3 == "-" || hex64($3)) { nk++; kp[nk] = $2; kv[nk] = $3; kg[nk] = $4; next }
	{ if (bad == "") bad = "line " NR }
	END { if (bad != "") { print "BAD", bad; exit }
		out = "OK"; n = 0
		for (i = 1; i <= nk; i++) {
			if (!(kg[i] in asset)) { print "BAD", "kernel row " i " names no group"; exit }
			if (rel !~ g2re(kp[i]) || (kv[i] != "-" && kv[i] != pv) || (kg[i] in used) || n >= max) continue
			used[kg[i]] = 1; n++; out = out " " kg[i] " " asset[kg[i]] " " gsha[kg[i]] }
		print out }')
	set -- $LOADERS
	[ "${1:-}" = OK ] || nogo loader "the loader map is malformed (${2:-?} ${3:-} ${4:-} ${5:-})"
	shift
	fact kernel_version_sha256 "${PVSHA:--}"
	[ $# -gt 0 ] || nogo loader "no loader in this app is for kernel $REL: $UNSUPPORTED. Nothing was changed"
	LOADERS="$*"
	groups=
	while [ $# -ge 3 ]; do
		ent=$(entry "$2")
		[ "${ent#* }" = "$3" ] || nogo loader "loader $1: its sha256 in entries.txt is not the map's"
		awk -v a="$2" '$1 == "file" && $2 == a { f = 1 } END { exit !f }' "$WORK/plan" ||
			nogo loader "loader $1: no offset in the plan"
		groups="$groups $1"
		shift 3
	done
	fact loader_candidates "${groups# }"
	say ok loader "kernel $REL: loader${groups}"
}

# The loader at $1 in its self-check mode, with the jump's own parameters (and any more given after $1). Passes when
# the insmod fails (the module never stays), the loader logged exactly one new "selfcheck returned" line and it says
# 0. A kernel that refuses the module (another kernel group's symbol versions) logs no such line: a fail.
selfcheck() {
	ko=$1
	shift
	SC_WHY=
	# The parameter must be the loader's own: the kernel ignores an unknown parameter, and the full line would then
	# run the loader for real.
	tr '\0' '\n' < "$ko" 2>/dev/null | grep -q '^parmtype=selfcheck_only:bool$' ||
		{ SC_WHY="the loader has no self-check mode"; return 1; }
	[ -e "$R/sys/module/quest_kexec" ] && { SC_WHY="a loader is already loaded"; return 1; }
	before=$(dmesg 2>/dev/null | grep -c 'quest_kexec: selfcheck returned ')
	# runs: the loader in its self-check mode; it returns an error with nothing opened, staged or changed
	insmod "$ko" image=$T/qkx-Image initrd=$T/qkx-initramfs dtb=$T/qkx-boot.dtb $PARAMS handoff=1 \
		apk_package=$PKG apk="$APK" apk_ino="$INO" apk_size="$SIZE" apk_manifest=$T/qkx-manifest.json "$@" \
		selfcheck_only=1 > /dev/null 2>&1
	rc=$?
	if [ -e "$R/sys/module/quest_kexec" ]; then
		rmmod quest_kexec > /dev/null 2>&1
		SC_WHY="the loader stayed loaded"
		return 1
	fi
	lines=$(dmesg 2>/dev/null | grep 'quest_kexec: selfcheck')
	after=$(echo "$lines" | grep -c 'quest_kexec: selfcheck returned ')
	verdict=$(echo "$lines" | grep 'quest_kexec: selfcheck: release ' | tail -n 1 | sed 's/^.*quest_kexec: selfcheck: //')
	last=$(echo "$lines" | grep 'quest_kexec: selfcheck returned ' | tail -n 1 | sed 's/^.*quest_kexec: selfcheck returned //')
	if [ "$rc" = 0 ]; then
		SC_WHY="insmod succeeded"
	elif [ "$after" != $((before + 1)) ]; then
		SC_WHY="the kernel refused this loader (insmod rc $rc): it is built for another kernel"
	elif [ "$last" != 0 ]; then
		SC_WHY="the loader refused this kernel (self-check $last${verdict:+; $verdict})"
	else
		fact selfcheck "${verdict:-passed}"
		return 0
	fi
	return 1
}

# prepare: the map's loaders for this kernel, each copied out of the APK and self-checked; the first that passes
# becomes qkx.ko. Nothing else has changed yet; a stop removes the copy.
probe_loaders() {
	set -- $LOADERS
	while [ $# -ge 3 ]; do
		copy_entry "$2" qkx-probe.ko
		[ "$(sha_of "$TT/qkx-probe.ko")" = "$3" ] || nogo loader "loader $1: sha256 differs from the map"
		if selfcheck "$TT/qkx-probe.ko"; then
			mv "$TT/qkx-probe.ko" "$TT/qkx.ko" || nogo loader "mv failed"
			fact loader "$1 $3"
			say ok selfcheck "loader $1 passed its self-check on kernel $REL"
			return 0
		fi
		fact selfcheck_failed "$1: $SC_WHY"
		say info selfcheck "loader $1: $SC_WHY"
		rm -f "$TT/qkx-probe.ko"
		shift 3
	done
	nogo selfcheck "no loader in this app passed its self-check on kernel $REL: $UNSUPPORTED. Nothing was changed"
}

# jump: the staged qkx.ko must be one of the map's loaders for this kernel.
staged_loader() {
	s=$(sha_of "$TT/qkx.ko")
	set -- $LOADERS
	while [ $# -ge 3 ]; do
		[ "$s" = "$3" ] && { LOADER_SHA=$3; LOADER_GROUP=$1; return 0; }
		shift 3
	done
	nogo stage "qkx.ko is not a loader for kernel $REL: run prepare again"
}

# --- checks -----------------------------------------------------------------------------------------------------
check_root() {
	[ "$(id -u 2>/dev/null)" = 0 ] || nogo root "not running as root (Magisk's su is needed)"
	say ok root "uid 0"
}

check_android() {
	[ "$(getprop sys.boot_completed)" = 1 ] || nogo android "Android has not finished starting; wait and try again"
	vdc checkpoint needsCheckpoint > /dev/null 2>&1
	rc=$?
	[ "$rc" = 0 ] || nogo android "a userdata checkpoint is pending (vdc $rc): restart Android once and try again"
	fact kernel "$(uname -r)"
	[ "$(getprop ro.crypto.uses_fs_ioc_add_encryption_key)" = true ] ||
		say warn android "the file-encryption keyring property is not set as on the tested build: the loader may refuse"
	say ok android "boot completed, no checkpoint pending"
}

check_battery() {
	b=$R/sys/class/power_supply/battery
	read -r cap < "$b/capacity" 2>/dev/null
	read -r tmp < "$b/temp" 2>/dev/null
	case ${cap:-x}${tmp:-x} in *[!0-9-]*) nogo battery "battery level or temperature unreadable" ;; esac
	fact battery "$cap% $tmp"
	[ "$cap" -ge "$MIN_LEVEL" ] || nogo battery "battery $cap %: charge to at least $MIN_LEVEL % first"
	[ "$tmp" -le "$MAX_TEMP" ] || nogo battery "battery temperature $tmp (0.1 C) is above 42.0 C: let the headset cool"
	say ok battery "$cap %, $tmp (0.1 C)"
}

# The loader's window must be plain System RAM (top-level /proc/iomem lines): an overlap with a reserved or secure
# region resets the device.
check_iomem() {
	awk -v lo="$WIN_LO" -v hi="$WIN_HI" '
	function hex(s,   i, c, v) { v = 0; s = tolower(s)
		for (i = 1; i <= length(s); i++) { c = index("0123456789abcdef", substr(s, i, 1)); if (!c) return -1; v = v * 16 + c - 1 }
		return v }
	/^[0-9a-fA-F]+-[0-9a-fA-F]+ : System RAM$/ { split($1, r, "-"); n++; a[n] = hex(r[1]); b[n] = hex(r[2]) }
	END { cur = hex(lo); end = hex(hi); moved = 1
		while (cur < end && moved) { moved = 0
			for (i = 1; i <= n; i++) if (a[i] <= cur && b[i] >= cur) { cur = b[i] + 1; moved = 1 } }
		exit (cur >= end) ? 0 : 1 }' "$R/proc/iomem" ||
		nogo iomem "0x$WIN_LO-0x$WIN_HI is not plain System RAM on this build: a launch would reset the headset"
	say ok iomem "0x$WIN_LO-0x$WIN_HI is System RAM"
}

# The installed APK is the one the app runs from: one base.apk, a plain f2fs install, not incremental; its inode fits
# the handoff's IV scheme. Its sha256 goes into the manifest.
check_apk() {
	paths=$(pm path "$PKG" 2>/dev/null | tr -d '\r' | sed -n 's/^package://p')
	[ "$(echo "$paths" | grep -c .)" = 1 ] || nogo apk "pm path gives no single file (split APKs are not supported)"
	APK=$paths
	echo "$APK" | grep -Eqx "/data/app/~~[A-Za-z0-9_=-]+/$(echo "$PKG" | sed 's/\./\\./g')-[A-Za-z0-9_=-]+/base\.apk" ||
		nogo apk "unexpected install path $APK"
	[ -z "$PLAN_APK" ] || [ "$PLAN_APK" = "$APK" ] || nogo apk "the app runs from $PLAN_APK but pm path says $APK"
	[ "$(stat -f -c %T "$R${APK%/*}" 2>/dev/null)" = f2fs ] || nogo apk "the APK is not on f2fs (adopted storage?)"
	dumpsys package "$PKG" 2>/dev/null | grep -q 'isIncremental=true' &&
		nogo apk "installed incrementally: reinstall with adb install --no-incremental"
	set -- $(stat -c '%i %s' "$R$APK" 2>/dev/null)
	INO=${1:-} SIZE=${2:-}
	[ -n "$INO" ] && [ -n "$SIZE" ] || nogo apk "stat failed"
	awk -v i="$INO" 'BEGIN { exit !(i + 0 < 536870912) }' || nogo apk "inode $INO too large for the handoff"
	APK_SHA=$(sha_of "$R$APK")
	[ -n "$APK_SHA" ] || nogo apk "sha256 failed"
	fact apk "$APK"
	fact apk_ino "$INO"
	fact apk_size "$SIZE"
	fact apk_sha256 "$APK_SHA"
	say ok apk "installed base.apk, $SIZE bytes, inode $INO"
}

wifi_state() { dumpsys wifi 2>/dev/null | grep -m 1 'Wi-Fi is' | sed 's/.*Wi-Fi is //'; }

check_platform() {
	for d in a600000.dwc3 8c0000.qcom,qupv3_2_geni_se; do
		[ -e "$R/sys/bus/platform/devices/$d" ] || say warn platform "$d not found: the loader will refuse the launch safely"
	done
	fact wifi "$(wifi_state)"
}

# The fixed reserved-memory regions of the running Android's device tree (a reg, status okay) against the launch
# device tree's (<work>/reserved.txt, `r BASE SIZE NAME`, made by the app from the APK's boot.dtb): a region Android
# reserves that the launch device tree's regions do not cover means this Android build differs from the tested one,
# and Linux would use that memory as RAM. Reads only; a warning, never a stop.
check_resmem() {
	ref=$WORK/reserved.txt
	if [ ! -f "$ref" ] || [ "$(head -n 1 "$ref")" != "oqvr-reserved 1" ]; then
		say warn resmem "no list of the launch device tree's reserved regions: not compared"
		return 0
	fi
	d=$R$RM
	cells=$(od -An -v -tx1 "$d/#address-cells" "$d/#size-cells" 2>/dev/null | tr -d ' \n')
	if [ "$cells" != 0000000200000002 ]; then
		say warn resmem "Android's reserved-memory node is missing or not 2+2 cells: not compared"
		return 0
	fi
	live=$(for n in "$d"/*; do
		[ -f "$n/reg" ] || continue
		st=
		[ -f "$n/status" ] && st=$(tr -d '\0' < "$n/status")
		case $st in '' | okay | ok) ;; *) continue ;; esac
		echo "live ${n##*/} $(od -An -v -tx1 "$n/reg" | tr -s ' \n' '  ')"
	done)
	set -- $( { grep '^r ' "$ref"; echo "$live"; } | awk '
	function hex(s,   i, c, v) { v = 0; s = tolower(s)
		for (i = 1; i <= length(s); i++) { c = index("0123456789abcdef", substr(s, i, 1)); if (!c) return -1; v = v * 16 + c - 1 }
		return v }
	function short(s) { sub(/^0+/, "", s); return s == "" ? "0" : s }
	$1 == "r" && NF == 4 { no++; ob[no] = hex($2); oe[no] = hex($2) + hex($3); next }
	$1 == "live" { nb = NF - 2
		if (nb % 16) { odd++; next }
		for (k = 0; k < nb; k += 16) { a = ""; s = ""
			for (j = 0; j < 8; j++) { a = a $(3 + k + j); s = s $(11 + k + j) }
			nl++; ln[nl] = $2; la[nl] = a; ls[nl] = s; lb[nl] = hex(a); le[nl] = hex(a) + hex(s) } }
	END { miss = 0; out = ""
		for (i = 1; i <= nl; i++) { if (le[i] <= lb[i]) continue
			cur = lb[i]; moved = 1
			while (cur < le[i] && moved) { moved = 0
				for (k = 1; k <= no; k++) if (ob[k] <= cur && oe[k] > cur) { cur = oe[k]; moved = 1 } }
			if (cur < le[i]) { miss++; if (miss <= 4) out = out " " ln[i] "=0x" short(la[i]) "+0x" short(ls[i]) } }
		print nl + 0, no + 0, miss + odd, out }')
	total=${1:-0} ours=${2:-0} miss=${3:-0}
	shift 3 2>/dev/null
	fact resmem "android $total, launch dtb $ours, not covered $miss $*"
	if [ "$ours" = 0 ]; then
		say warn resmem "the launch device tree's list is empty: not compared"
	elif [ "$miss" = 0 ]; then
		say ok resmem "Android's $total fixed reserved regions all lie in the launch device tree's reserved memory"
	else
		say warn resmem "this Android build reserves memory the launch device tree does not ($miss: $*): it differs from the tested build, and Linux would use that memory as RAM"
	fi
	return 0
}

checks() {
	check_root
	check_android
	check_battery
	check_iomem
	check_apk
	check_platform
}

# --- quiesce (the same steps as the reviewed host-driven launch) ------------------------------------------------
gdsc() {
	for r in "$R"/sys/class/regulator/regulator.*; do
		[ "$(cat "$r/name" 2>/dev/null)" = mdss_core_gdsc ] && cat "$r/state" 2>/dev/null
	done
}

# GIC lines 615 (i2c) and 617 (the syncboss UART) must not advance over a second: the syncboss link idle.
qup2_counts() {
	grep -E 'GICv3 (615|617) ' "$R/proc/interrupts" 2>/dev/null |
		awk '{ s = 0; for (i = 2; i <= NF; i++) { if ($i !~ /^[0-9]+$/) break; s += $i } printf "%s=%d ", $1, s }'
}

wifi_off() {
	st=$(wifi_state)
	if [ "$st" != enabled ]; then
		say ok wifi "Android Wi-Fi is ${st:-unknown}"
		return
	fi
	if [ "$WIFI_OFF" != 1 ]; then
		say warn wifi "Android Wi-Fi is on and the option to turn it off is off"
		return
	fi
	CHANGED=1
	WIFI_WAS_ON=1
	fact wifi_was_on 1
	# writes: Android's Wi-Fi setting, off (back on after the return or a failed launch)
	cmd wifi set-wifi-enabled disabled > /dev/null 2>&1 || svc wifi disable > /dev/null 2>&1
	i=0
	while [ $i -lt 10 ]; do
		[ "$(wifi_state)" = disabled ] && { say ok wifi "Android Wi-Fi turned off"; return; }
		sleep 1
		i=$((i + 1))
	done
	say warn wifi "Android Wi-Fi did not turn off within 10 s"
}

quiesce() {
	if [ "$(gdsc)" != enabled ]; then
		# writes: the wake key (wakes a sleeping display; does nothing on an awake one)
		input keyevent 224 > /dev/null 2>&1
		i=0
		while [ $i -lt 10 ] && [ "$(gdsc)" != enabled ]; do sleep 1; i=$((i + 1)); done
		[ "$(gdsc)" = enabled ] || nogo display "the display power domain stays off: press the power button briefly and try again"
	fi
	say ok display "display power domain on"

	a=$(qup2_counts)
	sleep 1
	b=$(qup2_counts)
	if [ -z "$a" ]; then
		say warn qup2 "the syncboss interrupt lines were not found on this build"
	elif [ "$a" != "$b" ]; then
		nogo qup2 "the syncboss link is busy ($a-> $b)"
	else
		say ok qup2 "syncboss link idle"
	fi

	CHANGED=1
	# writes: stops Android's serial service for the syncboss UART (runtime; back at the next Android start)
	stop vendor.catty-1-0 > /dev/null 2>&1
	[ "$(getprop init.svc.vendor.catty-1-0)" = stopped ] || nogo catty "vendor.catty-1-0 did not stop"
	ls -l "$R"/proc/*/fd 2>/dev/null | grep -q ttyHS14 && nogo catty "something still holds ttyHS14"
	say ok catty "stopped, ttyHS14 free"

	for svc in trackingservice cameraserver; do
		# writes: stops the camera users (runtime; back at the next Android start)
		stop "$svc" > /dev/null 2>&1
		i=0
		while [ $i -lt 5 ] && [ "$(getprop "init.svc.$svc")" != stopped ]; do sleep 1; i=$((i + 1)); done
		st=$(getprop "init.svc.$svc")
		if [ "$st" = stopped ]; then say ok cameras "$svc stopped"; else say warn cameras "$svc is ${st:-unknown}"; fi
	done

	# writes: a wake lock named qkx (runtime) keeps Android out of autosleep while the display is off
	echo qkx > "$R/sys/power/wake_lock"
	grep -qw qkx "$R/sys/power/wake_lock" || nogo wakelock "the qkx wake lock is not held"
	say ok wakelock "held"
}

# The secure ION ranges, captured as late as possible: ion_secmap.ko prints them and refuses to stay loaded.
ionsec() {
	insmod "$TT/ion_secmap.ko" > /dev/null 2>&1
	n=0
	for r in $(dmesg 2>/dev/null | tac | sed '/ionsec: begin/q' | grep -o 'ionsec: 0x[0-9a-f]*-0x[0-9a-f]*' | sed 's/ionsec: //'); do
		echo "OQVR_IONSEC $r"
		n=$((n + 1))
	done
	[ "$n" -gt 0 ] || nogo ionsec "ion_secmap returned no ranges: the jump could touch secure memory"
	say ok ionsec "$n secure ranges"
}

display_off() {
	# writes: the VR power manager's automation off and the sleep key: Android blanks the display itself
	am broadcast -a com.oculus.vrpowermanager.automation_disable > /dev/null 2>&1
	input keyevent 223 > /dev/null 2>&1
	i=0
	while [ $i -lt 5 ]; do
		p=$(dumpsys power 2>/dev/null | grep -E 'mWakefulness=|mHoldingDisplaySuspendBlocker=')
		d=$(dumpsys display 2>/dev/null | grep -E 'mScreenState=')
		if echo "$p" | grep -q 'mWakefulness=Asleep' && echo "$p" | grep -q 'mHoldingDisplaySuspendBlocker=false' &&
			[ -n "$d" ] && ! echo "$d" | grep -qv 'mScreenState=OFF'; then
			return 0
		fi
		sleep 1
		i=$((i + 1))
	done
	return 1
}

STAGED="qkx-Image qkx-initramfs qkx-initramfs.base qkx-boot.dtb qkx-manifest.json qkx.ko qkx-probe.ko qkx_marker.ko ion_secmap.ko qkx-params.tmp qkx-user.tmp qkx-user.cpio"
undo() {
	# writes: drops the qkx wake lock; removes the staged files
	echo qkx > "$R/sys/power/wake_unlock" 2>/dev/null
	for f in $STAGED; do rm -f "$TT/$f" "$TT/$f.tmp"; done
	if [ "$WIFI_WAS_ON" = 1 ]; then
		# writes: Android's Wi-Fi setting back on
		cmd wifi set-wifi-enabled enabled > /dev/null 2>&1 || svc wifi enable > /dev/null 2>&1
		say info wifi "Android Wi-Fi turned back on"
	fi
}

# --- verbs ------------------------------------------------------------------------------------------------------
v_check() {
	read_plan
	checks
	read_entries
	select_loader
	check_resmem
	say ok check "ready to launch"
}

v_prepare() {
	read_plan
	checks
	read_entries
	select_loader
	check_resmem
	loader_params
	probe_loaders
	wifi_off
	quiesce
	CHANGED=1
	copy_entry oqvr/boot/kernel.img qkx-Image
	copy_entry oqvr/boot/initramfs.img qkx-initramfs.base
	copy_entry oqvr/boot/marker_read.ko qkx_marker.ko
	copy_entry oqvr/boot/ion_secmap.ko ion_secmap.ko
	say ok copy "boot files copied out of the APK and checked"
	ionsec
	say ok prepare "prepared"
}

made() { awk -v n="$1" '$1 == "made" && $2 == n { print $3, $4; exit }' "$WORK/plan"; }
stage_made() {
	set -- "$1" "$2" $(made "$1")
	[ -n "${3:-}" ] && [ -n "${4:-}" ] || nogo stage "$1: not in the plan"
	[ "$(size_of "$WORK/$1")" = "$3" ] && [ "$(sha_of "$WORK/$1")" = "$4" ] || nogo stage "$1 differs from the plan"
	# writes: a loader input file under /data/local/tmp (root, 0600; removed by cleanup)
	cp "$WORK/$1" "$TT/$2.tmp" && mv "$TT/$2.tmp" "$TT/$2" || nogo stage "$1: copy failed"
	[ "$(sha_of "$TT/$2")" = "$4" ] || nogo stage "$2: sha256 after the copy differs"
}

# The loader's parameters as built into the APK (the reviewed jump line), plus the handoff's.
loader_params() {
	copy_entry oqvr/boot/loader-params.txt qkx-params.tmp
	PARAMS=$(head -n 1 "$TT/qkx-params.tmp")
	rm -f "$TT/qkx-params.tmp"
	echo "$PARAMS" | grep -q '[^A-Za-z0-9_=,./ -]' && nogo params "loader-params.txt has unexpected characters"
	for w in $PARAMS; do
		case $w in
		execute=1) have_exec=1 ;;
		image=* | initrd=* | dtb=* | handoff=* | apk=* | apk_*=* | extra=* | extra_*=* | key_selftest=* | \
		raw_read_ok=* | test_* | selfcheck_only=* | \
		preflight_only=* | warm_reset_test=* | watchdog_control=* | post_shutdown_probe=* | bypass_resolve_only=*)
			nogo params "loader-params.txt sets $w" ;;
		esac
	done
	[ "${have_exec:-}" = 1 ] || nogo params "loader-params.txt lacks execute=1"
}

v_jump() {
	read_plan
	CHANGED=1
	WIFI_WAS_ON=$(plan_get wifi_was_on)
	checks
	read_entries
	select_loader
	for f in qkx-Image qkx-initramfs.base qkx.ko qkx_marker.ko; do
		[ -f "$TT/$f" ] || nogo stage "$f missing: run prepare first"
	done
	staged_loader
	loader_params
	stage_made boot.dtb qkx-boot.dtb
	stage_made manifest.json qkx-manifest.json
	[ "$(size_of "$TT/qkx-boot.dtb")" -le "$DTB_MAX" ] || nogo stage "the DTB is over the handoff's limit"
	[ "$(size_of "$TT/qkx-manifest.json")" -le "$MANIFEST_MAX" ] || nogo stage "the manifest is over 64 KiB"
	grep -q "\"sha256\": \"$APK_SHA\"" "$TT/qkx-manifest.json" || nogo stage "the manifest does not name this APK's sha256"
	grep -q "\"size\": $SIZE," "$TT/qkx-manifest.json" || nogo stage "the manifest does not name this APK's size"
	# The initramfs: the APK's archive, then the user's settings in their fixed slot (the DTB's initrd end is set
	# for exactly this length).
	set -- $(made user.gz)
	[ "${1:-}" = "$USER_SLOT" ] || nogo stage "user.gz is not the $USER_SLOT-byte slot"
	stage_made user.gz qkx-user.tmp
	base=$(size_of "$TT/qkx-initramfs.base")
	# writes: the loader's initramfs under /data/local/tmp (root, 0600; removed by cleanup)
	cat "$TT/qkx-initramfs.base" "$TT/qkx-user.tmp" > "$TT/qkx-initramfs.tmp" && mv "$TT/qkx-initramfs.tmp" "$TT/qkx-initramfs" ||
		nogo stage "initramfs: write failed"
	rm -f "$TT/qkx-user.tmp" "$TT/qkx-initramfs.base"
	[ "$(size_of "$TT/qkx-initramfs")" = $((base + USER_SLOT)) ] || nogo stage "initramfs: wrong length"
	# The user's files (this headset's firmware and calibration), if the app made them: the loader's extra file,
	# mapped beside the APK; the manifest must name it with this size and sha256.
	EXTRA=
	set -- $(made user-files.cpio)
	if [ -n "${1:-}" ]; then
		awk -v n="$1" -v m="$EXTRA_MAX" 'BEGIN { exit !(n + 0 > 0 && n + 0 <= m + 0) }' ||
			nogo stage "user-files.cpio is not 1 byte to 64 MiB"
		stage_made user-files.cpio qkx-user.cpio
		set -- $(stat -c '%i %s' "$TT/qkx-user.cpio" 2>/dev/null)
		XINO=${1:-} XSIZE=${2:-}
		[ -n "$XINO" ] && [ -n "$XSIZE" ] || nogo stage "qkx-user.cpio: stat failed"
		awk -v i="$XINO" 'BEGIN { exit !(i + 0 < 536870912) }' || nogo stage "qkx-user.cpio: inode $XINO too large for the handoff"
		XSHA=$(sha_of "$TT/qkx-user.cpio")
		tr -d '\n' < "$TT/qkx-manifest.json" | grep -q "\"name\": \"qkx-user.cpio\", *\"size\": $XSIZE, *\"sha256\": \"$XSHA\"" ||
			nogo stage "the manifest does not name the user's files with their size and sha256"
		EXTRA="extra=$T/qkx-user.cpio extra_ino=$XINO extra_size=$XSIZE"
		say ok files "the user's files staged ($XSIZE bytes)"
	else
		say info files "no user's files: Linux uses what its image carries"
	fi
	# The loader and the APK's files once more, right before the load.
	for a in kernel.img:qkx-Image marker_read.ko:qkx_marker.ko; do
		set -- $(entry "oqvr/boot/${a%%:*}")
		[ "$(sha_of "$TT/${a#*:}")" = "${2:-x}" ] || nogo stage "${a#*:} changed since prepare"
	done
	[ "$(sha_of "$TT/qkx.ko")" = "$LOADER_SHA" ] || nogo stage "qkx.ko changed since prepare"
	sync
	say ok stage "loader inputs staged and checked"
	# The loader's self-check once more, with the jump's whole line, right before the display goes off.
	selfcheck "$TT/qkx.ko" $EXTRA || nogo selfcheck "loader $LOADER_GROUP: $SC_WHY: $UNSUPPORTED. Nothing was launched"
	say ok selfcheck "loader $LOADER_GROUP passed its self-check with the jump's parameters"
	fact reset_reason "$(dmesg 2>/dev/null | grep -iE 'Power-off reason' | tail -n 1 | sed 's/^\[[^]]*\] *//')"

	say info jump "the display goes dark now; to return to Android later, hold the power key 3-6 s"
	display_off || { input keyevent 224 > /dev/null 2>&1; nogo display "the display did not go to sleep"; }
	# writes: clears the previous retained log (the marker module stays loaded only for this)
	insmod "$TT/qkx_marker.ko" clear=1 > /dev/null 2>&1
	rmmod marker_read > /dev/null 2>&1
	# writes: the loader; with execute=1 it does not return when the jump happens
	insmod "$TT/qkx.ko" image=$T/qkx-Image initrd=$T/qkx-initramfs dtb=$T/qkx-boot.dtb $PARAMS handoff=1 \
		apk_package=$PKG apk="$APK" apk_ino="$INO" apk_size="$SIZE" apk_manifest=$T/qkx-manifest.json $EXTRA
	rc=$?
	dmesg 2>/dev/null | grep quest_kexec | tail -n 5 | sed 's/^/OQVR_FACT loader /'
	rmmod quest_kexec > /dev/null 2>&1
	input keyevent 224 > /dev/null 2>&1
	nogo jump "the loader returned (insmod rc $rc) without jumping: nothing was launched"
}

v_cleanup() {
	[ "${1:-}" = wifi-on ] && WIFI_WAS_ON=1
	undo
	say ok cleanup "staged files removed"
}

[ "$(id -u 2>/dev/null)" = 0 ] || { say stop root "not running as root"; echo "OQVR_LAUNCH_END 1"; exit 1; }
VERB=${1:-}
WORK=${2:-}
case $VERB in
check | prepare | jump)
	case $WORK in /data/user/0/$PKG/* | /data/data/$PKG/*) ;; *) [ -n "$R" ] || nogo args "work directory $WORK is not the app's" ;; esac
	"v_$VERB"
	;;
cleanup) v_cleanup "$WORK" ;;
*) echo "usage: launch.sh check|prepare|jump WORK | cleanup [wifi-on]" >&2; exit 2 ;;
esac
echo "OQVR_LAUNCH_END 0"
