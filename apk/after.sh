#!/system/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# after.sh: the root half of the report the app builds after the return to Android. The app (AfterReturn) runs it
# through Magisk's su:
#
#   su -c "sh <files>/bin/after.sh report [READER_SHA256]"
#
# It only reads, and prints what it read for the app; it writes no file or setting. The one module it loads is the
# launch's own reader (below), which only reads, and it unloads it again. The app redacts every line (Redact.java) and
# writes the report into its own private storage; the user downloads it from there. The app runs this before
# `launch.sh cleanup`, which removes the launch's staged files (the reader among them) and handles Android Wi-Fi.
#
# What it reads (a fixed list):
#   Linux's own dump record and console      read from RAM by the launch's staged marker_read.ko (root's staging
#                                            directory, its sha256 = READER_SHA256, the one the launch checked) in
#                                            its read-only linux_log mode: /proc/oqvr_linux_log/{zones,dmesg,console},
#                                            at most 1 MiB each; then the module is unloaded. Android's pstore never
#                                            shows these zones (they sit in Android's first dump record, apart from
#                                            its header), so Android's crash reporter can neither remove nor send them.
#   /sys/fs/pstore/{console,pmsg,dmesg}-ramoops-*   pmsg is the Linux session's (the init's stage lines; Linux's
#                                            pmsg zone is Android's); console and dmesg are Android's own from before
#                                            the launch, or Linux's console under an older device tree. At most 1 MiB
#                                            each
#   dmesg lines "Power-on reason" / "Power-off reason", the PMIC's power_on_reason / power_off_reason in sysfs and
#   the boot reason properties                     why the headset came back the way it did
#   a few build properties, uname, /proc/version, /proc/uptime, the battery's level, temperature and status
#   both battery gauges (Android's PMIC gauge and the pack's bq27z561): capacity, temperature, voltage, current,
#   learned and design capacity, cycles, health
#
# Output for the app: `OQVR_REPORT_BEGIN NAME`, then each line of NAME prefixed with `|`, then `OQVR_REPORT_END
# NAME`; last `OQVR_REPORT_DONE RC`. NUL bytes are dropped.
#
# Test mode: with OQVR_TEST_ROOT (a directory holding the file OQVR_TEST_ROOT) every device path is under it.
umask 077
MAX=1048576

R=
if [ -n "${OQVR_TEST_ROOT:-}" ]; then
	case $OQVR_TEST_ROOT in /?*) ;; *) echo "after.sh: bad OQVR_TEST_ROOT" >&2; exit 2 ;; esac
	[ -f "$OQVR_TEST_ROOT/OQVR_TEST_ROOT" ] || { echo "after.sh: OQVR_TEST_ROOT has no marker file" >&2; exit 2; }
	R=$OQVR_TEST_ROOT
fi

# section NAME: stdin into the output as NAME.
section() {
	echo "OQVR_REPORT_BEGIN $1"
	tr -d '\000' | sed 's/^/|/'
	echo
	echo "OQVR_REPORT_END $1"
}

[ "$(id -u 2>/dev/null)" = 0 ] || { echo "OQVR_REPORT_DONE 1"; exit 1; }
[ "${1:-}" = report ] || { echo "usage: after.sh report [READER_SHA256]" >&2; exit 2; }
READER=${2:-}
OWNER=0                      # the staging directory's owner (test mode: the test's user)
[ -n "$R" ] && OWNER=${OQVR_TEST_OWNER:-0}
LL=$R/proc/oqvr_linux_log

# linux_log: Linux's dump record and console, through the launch's staged reader; prints the outcome's line
# ("read: ..." or "not read: WHY") and leaves the sections in $LL while the module is loaded (the caller unloads it).
linux_log() {
	st=$R/data/local/tmp/qkx-stage
	ko=$st/qkx_marker.ko
	case $READER in
	'') echo "not read: no reader named (no launch, or the app predates it)"; return 1 ;;
	*[!0-9a-f]*) echo "not read: the reader's sha256 is malformed"; return 1 ;;
	esac
	[ ${#READER} = 64 ] || { echo "not read: the reader's sha256 is malformed"; return 1; }
	if [ -L "$st" ] || [ ! -d "$st" ]; then
		echo "not read: no staging directory (the launch's files were removed)"
		return 1
	fi
	[ "$(stat -c '%u %a' "$st" 2>/dev/null)" = "$OWNER 700" ] ||
		{ echo "not read: the staging directory is not root's 0700 directory"; return 1; }
	if [ -L "$ko" ] || [ ! -f "$ko" ]; then
		echo "not read: no staged reader"
		return 1
	fi
	s=$(sha256sum "$ko" 2>/dev/null)
	[ "${s%% *}" = "$READER" ] || { echo "not read: the staged reader is not the launch's"; return 1; }
	[ -e "$R/sys/module/marker_read" ] && { echo "not read: marker_read is already loaded"; return 1; }
	# loads: the launch's staged marker_read.ko (sha256 checked above) in its read-only linux_log mode; unloaded by
	# the caller
	insmod "$ko" linux_log=1 > /dev/null 2>&1
	rc=$?
	if [ ! -r "$LL/zones" ]; then
		unload_reader
		echo "not read: the reader did not load (insmod rc $rc; a reader without linux_log, or the kernel refused it)"
		return 1
	fi
	echo "read: $(tr '\n' ';' < "$LL/zones" 2>/dev/null | head -c 600)"
}

# The reader never stays loaded, also when the app goes away or this script is told to end while it reads (a caught
# signal is handled once the command at work has returned).
HAD_READER=
[ -e "$R/sys/module/marker_read" ] && HAD_READER=1
unload_reader() {
	[ -z "$HAD_READER" ] && [ -e "$R/sys/module/marker_read" ] || return 0
	# unloads: the reader loaded below
	rmmod marker_read > /dev/null 2>&1
}
trap unload_reader EXIT
trap 'exit 1' PIPE HUP INT TERM

if ll=$(linux_log); then
	head -c "$MAX" "$LL/zones" 2>/dev/null | section linux-log-zones
	for z in dmesg console; do
		head -c "$MAX" "$LL/$z" 2>/dev/null | section "linux-$z"
	done
	unload_reader || ll="$ll (rmmod failed: the reader stays loaded until Android restarts)"
fi
echo "$ll" | section linux-log

n=0
for kind in console pmsg dmesg; do
	for f in "$R"/sys/fs/pstore/$kind-ramoops-*; do
		[ -f "$f" ] || continue
		head -c "$MAX" "$f" 2>/dev/null | section "pstore-${f##*/}"
		n=$((n + 1))
	done
done
echo "files $n" | section pstore-count
ls -l "$R/sys/fs/pstore/" 2>&1 | head -n 20 | section pstore-ls

dmesg 2>/dev/null | grep -iE 'Power-on reason|Power-off reason' | sed 's/^\[[^]]*\] *//' | head -n 20 |
	section power-reasons-dmesg
for f in "$R"/sys/bus/platform/devices/*power-on*/power_o*_reason; do
	[ -r "$f" ] && echo "${f#"$R"/sys/bus/platform/devices/}: $(head -c 200 "$f")"
done 2>/dev/null | head -n 20 | section power-reasons-pmic

for p in ro.boot.bootreason sys.boot.reason ro.boot.alarmboot ro.build.fingerprint ro.build.version.release \
	ro.build.version.incremental ro.build.version.security_patch ro.product.model ro.boot.slot_suffix; do
	echo "$p=$(getprop "$p")"
done | section android
{
	echo "uname -r: $(uname -r)"
	echo "version: $(head -c 400 "$R/proc/version" 2>/dev/null)"
	echo "uptime: $(head -c 100 "$R/proc/uptime" 2>/dev/null)"
} | section kernel
# Android's number (the PMIC gauge, battery) first, then the pack's own gauge (bq27z561-0, the one Linux reads): their
# capacities can differ on a worn pack, and the learned and design capacities, cycles, voltage and current show why.
b=$R/sys/class/power_supply/battery
for a in capacity temp status health; do
	echo "$a=$(head -c 40 "$b/$a" 2>/dev/null)"
done | section battery
for b in battery bq27z561-0; do
	for a in capacity temp voltage_now current_now charge_full charge_full_design cycle_count health soh; do
		[ -r "$R/sys/class/power_supply/$b/$a" ] && echo "$b $a=$(head -c 40 "$R/sys/class/power_supply/$b/$a" 2>/dev/null)"
	done
done | section gauges
echo "OQVR_REPORT_DONE 0"
