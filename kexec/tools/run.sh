#!/usr/bin/env bash
# Push a prepared payload plus the loader, verify hashes, and execute the kexec.
# Usage: run.sh <prepared-dir> [extra loader params...]
# Needs adb with either a working `su` (default) or a direct root shell
# (`adb root`; set QKX_ADB_ROOT=1). Files go only to /data/local/tmp.
set -uo pipefail
# Device shell wrapper. By default commands run under `su -c` (production builds
# with a working su); set QKX_ADB_ROOT=1 to run them in a direct root adb shell
# (`adb root`, userdebug/eng builds) instead. All device commands go through this
# so the choice is made in one place.
dsh() {
	if [ "${QKX_ADB_ROOT:-0}" = 1 ]; then
		adb shell "$1"
	else
		adb shell "su -c '$1'"
	fi
}
HERE=$(cd "$(dirname "$0")/.." && pwd)
P=$1; shift
T=/data/local/tmp
MOD=${QKX_LOADER_MODULE:-$HERE/module/quest_kexec.ko}
# QKX_MARKER_MODULE set but empty: the target keeps no log of its own in RAM, so
# no log reader is pushed or loaded.
MARKER=${QKX_MARKER_MODULE-$HERE/module/marker_read.ko}
. "$HERE/tools/board.sh"
BOARD=$(qkx_board_detect "${QKX_BOARD:-}") ||
	{ echo "run.sh: could not determine board (set QKX_BOARD or connect a device)"; exit 1; }
qkx_board_load "$BOARD" || exit 1

# The next kernel sends its panel driver's start-up registers to whatever panel
# is there: only a panel that driver is for gets a jump. The boot loader names
# the panel on Android's command line; of that only two values are taken (it has
# the serial number too). Reads only, and before anything is changed or pushed.
if [ -n "${QKX_PANELS:-}" ]; then
	INFO=$(dsh 'grep -oE "(msm_drm.dsi_display0|androidboot.hardware.revision)=[^ ]*" /proc/cmdline; echo "build=$(getprop ro.build.version.incremental)"' | tr -d '\r')
	RAW=$(sed -n 's/^msm_drm\.dsi_display0=//p' <<<"$INFO" | tail -1)
	REV=$(sed -n 's/^androidboot\.hardware\.revision=//p' <<<"$INFO" | tail -1)
	QOS=$(sed -n 's/^build=//p' <<<"$INFO" | tail -1)
	PANEL=${RAW%%:*}; PANEL=${PANEL#qcom,}
	echo "headset: board ${REV:-unknown}, panel ${PANEL:-unknown}, Quest OS ${QOS:-unknown}"
	PANEL_DT=
	while read -r p dt; do
		# shellcheck disable=SC2053
		[[ $PANEL == $p ]] && PANEL_DT=$dt
	done <<<"$QKX_PANELS"
	[ -n "$PANEL_DT" ] || {
		echo "refusing the jump: no driver for the display panel ${PANEL:-(no name)} (read: msm_drm.dsi_display0=${RAW:-(nothing)} in /proc/cmdline; accepted: $(sed 's/ .*//' <<<"$QKX_PANELS" | paste -sd' '); board ${REV:-unknown}, Quest OS ${QOS:-unknown})"
		exit 1
	}
fi
PARAMS="execute=1 preserve_watchdog=1 watchdog_recovery=0 core_hang_control=2 \
flush_rpmh=1 suspend_syncboss=1 disconnect_qmp=0 phase_delay_ms=300 \
syncboss_spi=$QKX_SYNCBOSS_SPI $*"

# The loader places/enters the Image at QKX_LO + text_offset. A mainline Image
# declares text_offset 0 (downstream Oculus 4.19 uses 0x80000). Pass the offset
# through from the prepared manifest, but only when it differs from the 0x80000
# default so the downstream insmod line is unchanged. An explicit
# kernel_text_offset= in the extra args (above) still wins.
if [ -f "$P/manifest.json" ] && [[ "$PARAMS" != *kernel_text_offset=* ]]; then
	TEXT_OFFSET=$(python3 -c "import json,sys;print(json.load(open(sys.argv[1])).get('text_offset',524288))" "$P/manifest.json" 2>/dev/null || echo 524288)
	[ "$TEXT_OFFSET" = 524288 ] || PARAMS="$PARAMS kernel_text_offset=$TEXT_OFFSET"
fi

SECMAP=${QKX_SECMAP_MODULE:-$HERE/module/ion_secmap.ko}
for f in "$MOD" ${MARKER:+"$MARKER"} "$P/Image" "$P/initramfs" "$P/boot.dtb"; do
	[ -f "$f" ] || { echo "missing $f"; exit 1; }
done
# Without the list of secure pages (below) the next kernel would map them, and
# the first access to one hangs the CPU.
[ -f "$SECMAP" ] || { echo "refusing the jump: no secure-page helper at $SECMAP"; exit 1; }
INITRD=$P/initramfs
PRIVATE_INITRD=
if [ -f "$P/require-stock-calibration" ] || [ "${QKX_INHERIT_CALIBRATION:-0}" = 1 ]; then
	PRIVATE_INITRD=$(mktemp)
	trap 'rm -f "$PRIVATE_INITRD"' EXIT
	python3 "$HERE/tools/stock-calibration-initramfs.py" "$INITRD" "$PRIVATE_INITRD" || exit 1
	INITRD=$PRIVATE_INITRD
fi
# Stock hyp-assigns secure ION pages to other VMs; they stay locked after
# kexec and any access from the next kernel hangs the CPU. Collect them as
# late as possible and hand them over as one no-map reserved-memory node.
DTB=$P/boot.dtb
rm -f "$P/ionsec.txt"
md5() { md5sum < "$1" | cut -d' ' -f1; }
rmd5() { dsh "md5sum $T/$1" | awk '{print $1}'; }
# The list ion_secmap prints, from this load only: exactly one new `ionsec:
# begin`, a closing `ionsec: total` equal to the ranges' sum, no `refused`.
# Prints the range lines, or says why not and fails.
read_secmap() {
	local before after rc log block why total sum=0 line a b
	if dsh "[ -e /sys/module/ion_secmap ] && echo loaded" | grep -q loaded; then
		echo "refusing the jump: ion_secmap is already loaded" >&2; return 1
	fi
	before=$(dsh "dmesg" | grep -c 'ionsec: begin')
	log=$(dsh "insmod $T/ion_secmap.ko 2>&1; echo insmod_rc=\$?; dmesg")
	rc=$(sed -n 's/^insmod_rc=\([0-9]*\).*/\1/p' <<<"$log" | head -1)
	after=$(grep -c 'ionsec: begin' <<<"$log")
	why=$(grep -o 'ionsec: the self-check refused.*' <<<"$log" | tail -1 | tr -d '\r')
	if [ "$after" != $((before + 1)) ]; then
		echo "refusing the jump: ion_secmap gave no new list (insmod rc ${rc:-?}, lists in the log $before before, $after after${why:+; last: $why})" >&2
		return 1
	fi
	block=$(tac <<<"$log" | sed '/ionsec: begin/q' | tac | tr -d '\r')
	why=$(grep -o 'ionsec: refused.*' <<<"$block" | head -1)
	total=$(sed -n 's/.*ionsec: total \([0-9]*\) KiB.*/\1/p' <<<"$block" | head -1)
	if [ -n "$why" ] || [ -z "$total" ]; then
		echo "refusing the jump: the secure-page list is incomplete (${why:-no total line})" >&2
		return 1
	fi
	block=$(grep -o 'ionsec: 0x[0-9a-f]*-0x[0-9a-f]*' <<<"$block")
	while IFS=' -' read -r line a b; do
		[ -n "$b" ] && sum=$((sum + b - a))
	done <<<"$block"
	if [ $((sum >> 10)) != "$total" ] || [ "$total" = 0 ]; then
		echo "refusing the jump: the secure-page list holds $((sum >> 10)) KiB in $(grep -c . <<<"$block") ranges, its total line says $total KiB" >&2
		return 1
	fi
	echo "$block"
}
adb push "$SECMAP" $T/ion_secmap.ko >/dev/null
if [ "$(md5 "$SECMAP")" != "$(rmd5 ion_secmap.ko)" ]; then
	echo "refusing the jump: ion_secmap.ko on the headset is not $SECMAP (md5 $(rmd5 ion_secmap.ko), expected $(md5 "$SECMAP"))"
	exit 1
fi
# Preserve Android's live hardware state by default. Stopping services
# drops hardware/firmware votes and prevents this target from starting.
if [ "${QKX_STOP_ANDROID:-0}" = 1 ]; then
	dsh "stop; for s in cameraserver virtual_camera bootanim \
		vendor.oculus.hardware.composer-service vendor.qti.hardware.display.composer \
		vendor.qti.hardware.display.allocator; do stop \$s; done; sleep 8; \
		echo 3 > /proc/sys/vm/drop_caches; sleep 2"
fi
if [ "${GIVEBACK:-0}" = 1 ]; then
	# Return the pages to HLOS with the stock unassign calls; only
	# what the hypervisor refuses still needs reserving.
	adb push "$HERE/module/qkx_giveback.ko" $T/qkx_giveback.ko >/dev/null
	dsh "insmod $T/qkx_giveback.ko; dmesg" | tac |
		sed '/giveback: begin/q' > "$P/giveback.txt"
	grep -o 'giveback: returned.*' "$P/giveback.txt" ||
		{ echo "giveback did not run"; exit 1; }
	grep -o 'giveback: kept 0x[0-9a-f]*-0x[0-9a-f]*' "$P/giveback.txt" |
		sed 's/giveback: kept/ionsec:/' > "$P/ionsec.txt"
else
	read_secmap > "$P/ionsec.txt" || exit 1
fi
# Empty only after a giveback that kept nothing.
if [ -s "$P/ionsec.txt" ]; then
	DTB=$(mktemp --suffix=.dtb)
	cp "$P/boot.dtb" "$DTB"
	# Early memblock can't grow its region array (the next kernel panics
	# before its console if a no-map range arrives with it full), so every
	# no-map range costs a split: merge into 2 MiB-aligned blocks, then join
	# the closest neighbours until at most MAX remain. A joined gap becomes
	# no-map too: only more memory is withheld, never less.
	REG=$(python3 - "$P/ionsec.txt" "$DTB" <<'EOF'
import re, struct, subprocess, sys
A = 2 << 20
MAX = 40
ionsec, dtb = sys.argv[1], sys.argv[2]


def reg(node, prop='reg'):
    r = subprocess.run(['fdtget', '-t', 'x', dtb, node, prop],
                       capture_output=True, text=True)
    c = [int(x, 16) for x in r.stdout.split()] if r.returncode == 0 else []
    return [((c[i] << 32) | c[i + 1],
             ((c[i] << 32) | c[i + 1]) + ((c[i + 2] << 32) | c[i + 3]))
            for i in range(0, len(c) - 3, 4)]


def hit(a, b, rs):
    return any(a < y and x < b for x, y in rs)


m = []
for a, b in sorted(tuple(int(x, 16) for x in re.findall(r'0x[0-9a-f]+', l))
                   for l in open(ionsec)):
    a &= ~(A - 1)
    b = (b + A - 1) & ~(A - 1)
    if m and a <= m[-1][1]:
        m[-1][1] = max(m[-1][1], b)
    else:
        m.append([a, b])
n0, s0 = len(m), sum(b - a for a, b in m)
mem = []
for a, b in sorted(reg('/memory')):
    if mem and a <= mem[-1][1]:
        mem[-1][1] = max(mem[-1][1], b)
    else:
        mem.append([a, b])
# What the next kernel has reserved before it marks these blocks: the
# loader's window (kernel, initrd, DTB), the initrd, /memreserve/ and every
# reserved-memory node without no-map. A no-map block overlapping one of
# them is refused whole and its secure pages stay mapped.
busy = [(0x90000000, 0x93400000)]
ird = subprocess.run(['fdtget', '-t', 'x', dtb, '/chosen', 'linux,initrd-start',
                      'linux,initrd-end'], capture_output=True, text=True).stdout.split()
if len(ird) == 4:
    busy.append((int(ird[0], 16) << 32 | int(ird[1], 16),
                 int(ird[2], 16) << 32 | int(ird[3], 16)))
h = open(dtb, 'rb').read()
o = struct.unpack_from('>I', h, 16)[0]
while struct.unpack_from('>QQ', h, o) != (0, 0):
    a, n = struct.unpack_from('>QQ', h, o)
    busy.append((a, a + n))
    o += 16
nomap = []
r = subprocess.run(['fdtget', '-l', dtb, '/reserved-memory'],
                   capture_output=True, text=True)
if not mem or r.returncode:
    sys.exit('ionsec: cannot read /memory or /reserved-memory from ' + dtb)
for n in r.stdout.split():
    if n == 'qkx-ionsec':
        continue
    p = subprocess.run(['fdtget', '-p', dtb, '/reserved-memory/' + n],
                       capture_output=True, text=True).stdout.split()
    (nomap if 'no-map' in p else busy).extend(reg('/reserved-memory/' + n))
# Join only across a gap inside one /memory range that touches no range
# the DTB reserves (no-map or not).
while len(m) > MAX:
    g = [(m[i + 1][0] - m[i][1], i) for i in range(len(m) - 1)
         if any(x <= m[i][1] and m[i + 1][0] <= y for x, y in mem)
         and not hit(m[i][1], m[i + 1][0], busy + nomap)]
    if not g:
        sys.exit('ionsec: cannot merge %d blocks to <= %d (no joinable gap '
                 'left at %d)' % (n0, MAX, len(m)))
    i = min(g)[1]
    m[i][1] = m.pop(i + 1)[1]
bad = ['0x%x-0x%x' % (a, b) for a, b in m if hit(a, b, busy)]
if bad:
    sys.exit('ionsec: block(s) overlap a reserved range and would stay '
             'mapped: ' + ' '.join(bad))
print('merged %d blocks to %d (+%d MiB no-map)' %
      (n0, len(m), (sum(b - a for a, b in m) - s0) >> 20), file=sys.stderr)
print(' '.join('0x%x 0x%x 0x%x 0x%x' % (a >> 32, a & 0xffffffff,
               (b - a) >> 32, (b - a) & 0xffffffff) for a, b in m))
EOF
) || { echo "refusing the jump: secure-range reservation failed"; exit 1; }
	[ -n "$REG" ] || { echo "refusing the jump: no secure-range blocks"; exit 1; }
	fdtput -c "$DTB" /reserved-memory/qkx-ionsec &&
	fdtput -t x "$DTB" /reserved-memory/qkx-ionsec reg $REG &&
	fdtput -t s "$DTB" /reserved-memory/qkx-ionsec no-map "" ||
		{ echo "failed to add ionsec reservation"; exit 1; }
	echo "reserved $(wc -l < "$P/ionsec.txt") secure ranges as $(($(echo $REG | wc -w) / 4)) blocks"
fi

# The appended calibration archive changes the initrd length. Keep /chosen
# consistent with the verified bytes staged by the loader.
if [ -n "$PRIVATE_INITRD" ]; then
	if [ "$DTB" = "$P/boot.dtb" ]; then
		DTB=$(mktemp --suffix=.dtb)
		cp "$P/boot.dtb" "$DTB"
	fi
	END=$(python3 - "$DTB" "$INITRD" <<'EOF'
import pathlib, subprocess, sys
cells = subprocess.check_output(['fdtget', '-t', 'x', sys.argv[1], '/chosen', 'linux,initrd-start'], text=True).split()
start = 0
for c in cells:
    start = (start << 32) | int(c, 16)
end = start + pathlib.Path(sys.argv[2]).stat().st_size
print(hex(end >> 32), hex(end & 0xffffffff))
EOF
) || exit 1
	fdtput -t x "$DTB" /chosen linux,initrd-end $END || exit 1
fi

# Userspace-from-APK handoff (docs/USERSPACE_HANDOFF.md): QKX_HANDOFF_MANIFEST
# names the host qkx-manifest.json of a payload APK already installed on the
# headset. Pre-check the install, push the manifest, reserve the key page and
# metadata region in the target DTB, and pass handoff=1 with the APK identity.
if [ -n "${QKX_HANDOFF_MANIFEST:-}" ]; then
	HPARAMS=$("$HERE/tools/handoff-prepare.sh" "$QKX_HANDOFF_MANIFEST") || exit 1
	if [ "$DTB" = "$P/boot.dtb" ]; then
		DTB=$(mktemp --suffix=.dtb)
		cp "$P/boot.dtb" "$DTB"
	fi
	"$HERE/tools/handoff-dtb.sh" "$DTB" || exit 1
	PARAMS="$PARAMS $HPARAMS"
fi

# The panel's compatible, by which the next kernel's driver chooses the
# registers it sends: this headset's, and no other in the whole device tree. A
# tree that names no panel of this driver is left alone: nothing is sent.
if [ -n "${QKX_PANELS:-}" ]; then
	panels() { tr -c 'A-Za-z0-9,-' '\n' < "$DTB" | grep -oiE "$QKX_PANEL_COMPATIBLES"; }
	if [ -n "$(panels)" ]; then
		if [ "$DTB" = "$P/boot.dtb" ]; then
			DTB=$(mktemp --suffix=.dtb)
			cp "$P/boot.dtb" "$DTB"
		fi
		fdtget "$DTB" "$QKX_PANEL_NODE" compatible >/dev/null 2>&1 &&
			fdtput -t s "$DTB" "$QKX_PANEL_NODE" compatible "$PANEL_DT" ||
			{ echo "refusing the jump: cannot name the display panel in $QKX_PANEL_NODE"; exit 1; }
		[ "$(panels)" = "$PANEL_DT" ] || {
			echo "refusing the jump: the device tree names the display panels $(panels | paste -sd' ') (this headset's is $PANEL; accepted: $PANEL_DT, once)"
			exit 1
		}
		echo "display panel in the device tree: $PANEL_DT"
	else
		echo "the device tree names no display panel of this board: left as it is"
	fi
fi

# QKX_DTB_CHECK names a host command, run as `$QKX_DTB_CHECK <final dtb>`
# before anything is pushed; a nonzero exit refuses the jump.
if [ -n "${QKX_DTB_CHECK:-}" ]; then
	$QKX_DTB_CHECK "$DTB" || { echo "refusing the jump: DTB check failed"; exit 1; }
fi

adb push "$MOD" $T/qkx.ko >/dev/null
[ -z "$MARKER" ] || adb push "$MARKER" $T/qkx_marker.ko >/dev/null
adb push "$P/Image" $T/qkx-Image >/dev/null
adb push "$INITRD" $T/qkx-initramfs >/dev/null
adb push "$DTB" $T/qkx-boot.dtb >/dev/null
dsh "sync; sync"
for pair in "$MOD:qkx.ko" ${MARKER:+"$MARKER:qkx_marker.ko"} "$P/Image:qkx-Image" "$INITRD:qkx-initramfs" "$DTB:qkx-boot.dtb"; do
	l=${pair%%:*}; r=${pair##*:}
	[ "$(md5 "$l")" = "$(rmd5 "$r")" ] ||
		{ echo "hash mismatch: $r"; exit 1; }
done
# The PMIC latches why the SoC last went down. Read it here, before this run
# overwrites it, so a failed attempt can be attributed afterwards.
dsh 'dmesg | grep -iE "Power-on reason|Power-off reason"' 2>/dev/null |
	sed 's/^\[[^]]*\] *//' | tr -d '\r' > "$P/prev-reset-reason.txt"
[ -s "$P/prev-reset-reason.txt" ] &&
	echo "previous shutdown: $(grep -m1 -i 'Power-off reason' "$P/prev-reset-reason.txt" | sed 's/.*Power-off reason: //')"

# QSEE listeners are registered in TrustZone against stock-kernel buffers.
# Freezing their owners preserves those stale registrations across kexec, and
# the target then hangs in __qseecom_scm_call2_locked. Stop only TEE clients;
# do not use Android's broad `stop`, which drops required hardware votes.
if [ "${QKX_STOP_QSEE:-0}" = 1 ]; then
	dsh 'for s in vendor.oculus.hardware.attestation-service \
		vendor.oculus.devicecert-hal-1-0 gatekeeperd gatekeeper-1-0 \
		vendor.keymaster-4-1 vendor.spdaemon vendor.qseecomd; do \
		setprop ctl.stop $s; done; sleep 2; \
		echo qsee_services_stopped; \
		ps -A | grep -E "qseecomd|spdaemon|keymaster|gatekeeper|attestation|devicecert" || true' | tr -d '\r'
fi

# Invalidate the previous retained log so a reset can't reuse it.
[ -z "$MARKER" ] || dsh "insmod $T/qkx_marker.ko clear=1; rmmod marker_read" >/dev/null 2>&1
# Assignments made after the ion_secmap snapshot would be missing from the
# reservation; hypwatch (if loaded) shows whether that window saw any.
dsh "cat /proc/qkx_hypwatch 2>/dev/null" > "$P/hypwatch.txt" &&
	[ -s "$P/hypwatch.txt" ] && echo "hypwatch before jump: $(head -1 "$P/hypwatch.txt")"
echo "verified; executing: $PARAMS"
dsh "insmod $T/qkx.ko image=$T/qkx-Image initrd=$T/qkx-initramfs dtb=$T/qkx-boot.dtb $PARAMS"
sleep 2
if dsh true >/dev/null 2>&1; then
	echo "loader returned without jumping:"
	dsh "dmesg | grep quest_kexec | tail -5"
	dsh "rmmod quest_kexec" >/dev/null 2>&1
	exit 1
fi
echo "jumped. Expect USB gadget 1d6b:0105; then: telnet 10.42.0.2"
