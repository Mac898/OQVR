#!/system/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# after.sh: the root half of the report the app builds after the return to Android. The app (AfterReturn) runs it
# through Magisk's su:
#
#   su -c "sh <files>/bin/after.sh report"
#
# It only reads, and prints what it read for the app; it writes nothing (no file, no setting, no module). The app
# redacts every line (Redact.java) and writes the report into its own private storage; the user downloads it from
# there. The launch's staged files and Android Wi-Fi are handled before this by `launch.sh cleanup`.
#
# What it reads (a fixed list):
#   /sys/fs/pstore/{console,pmsg,dmesg}-ramoops-*   the retained log of the last Linux session (kernel console, the
#                                                  init's stage lines, a panic's dump), at most 1 MiB each
#   dmesg lines "Power-on reason" / "Power-off reason", the PMIC's power_on_reason / power_off_reason in sysfs and
#   the boot reason properties                     why the headset came back the way it did
#   a few build properties, uname, /proc/version, /proc/uptime, the battery's level, temperature and status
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
[ "${1:-}" = report ] || { echo "usage: after.sh report" >&2; exit 2; }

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
b=$R/sys/class/power_supply/battery
for a in capacity temp status health; do
	echo "$a=$(head -c 40 "$b/$a" 2>/dev/null)"
done | section battery
echo "OQVR_REPORT_DONE 0"
