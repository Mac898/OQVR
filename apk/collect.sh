#!/system/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# collect.sh: what this headset has of the files Linux needs, read through Android's own mounts. The app
# (Collect.java) runs it through Magisk's su:
#
#   su -c "sh <files>/bin/collect.sh scan"
#
# It only reads and prints; it writes nothing. For each firmware file listed below: its size and sha256
# (the app compares them with the files the APK's image was tested with and warns on a difference or a missing file;
# never a stop: Linux uses the version this headset has). For each per-unit calibration file: present or missing and
# its size only (never its contents or a hash of them). Never read: /persist/secnvm/, /persist/certificates/, any block device.
# The Bluetooth patch and NVM files (BT_FILES in BT_DIRS) have no fixed list: their names carry the chip's ROM
# version and their contents follow the Android build, so every such file is listed with its size and sha256.
#
# Output: `OQVR_COLLECT fw NAME SIZE SHA256 PATH`, `OQVR_COLLECT fw-missing NAME`, `OQVR_COLLECT bt NAME SIZE SHA256
# PATH`, `OQVR_COLLECT bt-missing PATTERN` (no file of that kind, e.g. qca/htnv??.bin), `OQVR_COLLECT unit NAME SIZE`,
# `OQVR_COLLECT unit-missing NAME`, `OQVR_COLLECT online COUNT`, `OQVR_COLLECT mcu NAME SIZE SHA256 PATH` (each copy of
# the headset MCU's firmware found) or `OQVR_COLLECT mcu-missing NAME`; last `OQVR_COLLECT_END RC`.
#
# Test mode: with OQVR_TEST_ROOT (a directory holding the file OQVR_TEST_ROOT) every device path is under it.
umask 077
R=
if [ -n "${OQVR_TEST_ROOT:-}" ]; then
	case $OQVR_TEST_ROOT in /?*) ;; *) echo "collect.sh: bad OQVR_TEST_ROOT" >&2; exit 2 ;; esac
	[ -f "$OQVR_TEST_ROOT/OQVR_TEST_ROOT" ] || { echo "collect.sh: OQVR_TEST_ROOT has no marker file" >&2; exit 2; }
	R=$OQVR_TEST_ROOT
fi
V=/vendor/firmware
M=/vendor/firmware_mnt/image
H=qcom/sm8250/oculus/hollywood
Q=ath11k/QCA6390/hw2.0

# The firmware, per Android build: NAME (its path under the image's firmware directory) and where Android keeps it,
# first match wins. The board file: the modem image's bdwlan.elf first (the one the kernel's Wi-Fi was tested with);
# Android's /vendor/etc/wifi copy can differ from it on the same build.
FIRMWARE="
qcom/a650_sqe.fw $V/a650_sqe.fw
qcom/a650_gmu.bin $V/a650_gmu.bin
$H/a650_zap.mbn $V/a650_zap.elf
$Q/amss.bin $M/qca6390/amss20.bin
$Q/m3.bin $M/qca6390/m3.bin
$Q/board.bin $M/qca6390/bdwlan.elf /vendor/etc/wifi/bdwlan.elf
$H/CM710X.bin $V/CM710X.bin
$H/venus.mdt $M/venus.mdt
$H/adsp.mdt $M/adsp.mdt
"
# The segments of the split images (NAME.mdt is the header, NAME.bNN the parts): the ones this headset has. Which
# numbers exist is the image's own matter, so another Android build may have more or fewer.
for i in venus adsp; do
	for p in "$R$M/$i.b"[0-9][0-9]; do
		[ -f "$p" ] && FIRMWARE="$FIRMWARE$H/${p##*/} $M/${p##*/}
"
	done
done

# The Bluetooth firmware: where Android keeps it (first directory with a name wins) and the names the kernel asks for
# (qca/htbtfw<rom>.tlv, qca/htnv<rom>.bin, <rom> two lower-case hex digits read from the chip).
BT_DIRS="/vendor/bt_firmware/image /vendor/firmware_mnt/image /vendor/firmware"
BT_FILES="htbtfw.tlv htnv.bin"

# The headset MCU's firmware as Android keeps it (Android installs it on the MCU, where it stays under Linux; Linux
# never writes it): every copy found, for the report only. Never copied for Linux.
MCU_FW="/odm/firmware/syncboss.bin /vendor/firmware/syncboss.bin"

# The per-unit calibration (presence and size only).
P=/persist
UNIT="
$P/wlan_mac.bin
$P/calibration/camera_calibration.json
$P/calibration/imu_calibration.json
$P/calibration/mag_calibration.json
$P/calibration/display/screen_offset.json
$P/calibration/display/uniformity.json
$P/calibration/audio/mic
$P/IPD_MIN
$P/IPD_MID
$P/IPD_MAX
$P/IPD_MIN_ADC
$P/IPD_MID_ADC
$P/IPD_MAX_ADC
"

[ "$(id -u 2>/dev/null)" = 0 ] || { echo "OQVR_COLLECT_END 1"; exit 1; }
[ "${1:-}" = scan ] || { echo "usage: collect.sh scan" >&2; exit 2; }

echo "$FIRMWARE" | while read -r name paths; do
	[ -n "$name" ] || continue
	hit=
	for p in $paths; do
		if [ -f "$R$p" ]; then
			set -- $(stat -c %s "$R$p" 2>/dev/null) $(sha256sum "$R$p" 2>/dev/null)
			echo "OQVR_COLLECT fw $name ${1:-?} ${2:-?} $p"
			hit=1
			break
		fi
	done
	[ -n "$hit" ] || echo "OQVR_COLLECT fw-missing $name"
done
for kind in $BT_FILES; do
	pat=${kind%.*}[0-9a-f][0-9a-f].${kind#*.}
	seen=
	for d in $BT_DIRS; do
		for p in "$R$d"/*; do
			[ -f "$p" ] || continue
			n=$(echo "${p##*/}" | tr A-Z a-z)
			case $n in $pat) ;; *) continue ;; esac
			case " $seen " in *" $n "*) continue ;; esac
			seen="$seen $n"
			set -- $(stat -c %s "$p" 2>/dev/null) $(sha256sum "$p" 2>/dev/null)
			echo "OQVR_COLLECT bt qca/$n ${1:-?} ${2:-?} ${p#$R}"
		done
	done
	[ -n "$seen" ] || echo "OQVR_COLLECT bt-missing qca/${kind%.*}??.${kind#*.}"
done
seen=
for p in $MCU_FW; do
	[ -f "$R$p" ] || continue
	set -- $(stat -c %s "$R$p" 2>/dev/null) $(sha256sum "$R$p" 2>/dev/null)
	echo "OQVR_COLLECT mcu ${p##*/} ${1:-?} ${2:-?} $p"
	seen=1
done
[ -n "$seen" ] || echo "OQVR_COLLECT mcu-missing syncboss.bin"
echo "$UNIT" | while read -r p; do
	[ -n "$p" ] || continue
	if [ -f "$R$p" ]; then
		echo "OQVR_COLLECT unit ${p#$P/} $(stat -c %s "$R$p" 2>/dev/null)"
	else
		echo "OQVR_COLLECT unit-missing ${p#$P/}"
	fi
done
n=$(ls "$R$P/calibration/online" 2>/dev/null | grep -c .)
echo "OQVR_COLLECT online ${n:-0}"
echo "OQVR_COLLECT_END 0"
