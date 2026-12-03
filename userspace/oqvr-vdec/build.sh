#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Build oqvr-vdec as a static aarch64 binary, and the oqvr-vdec test bundle.
#   KSRC=<linux 6.18 tree> userspace/oqvr-vdec/build.sh [bin]   -> OUT/oqvr-vdec, OUT/SHA256SUMS
#   KSRC=<linux 6.18 tree> userspace/oqvr-vdec/build.sh bundle  -> also OUT/oqvr-vdec.tar (oqvr-vdec + test streams)
# Environment:
#   KSRC   Linux 6.18 source tree for the uapi headers (required; the kernel/build.sh source tree works)
#   OUT    output directory (default: userspace/oqvr-vdec/out)
#   CROSS  cross prefix (default: aarch64-linux-gnu-)
# The binary is reproducible: stripped, no build id, source paths mapped. The bundle's streams come from the host's
# ffmpeg (libx264, libx265), so their bytes follow its version; REFERENCE.txt holds each stream's frame count and the
# MD5 of ffmpeg's own NV12 decode, which oqvr-vdec --md5 must match, then its profile, level and bitrate.
# The bundle: run.sh (correctness: every stream once, --md5), rate.sh (timing: unpaced, paced at 120 fps, both
# eyes at once, the level rewritten; no --md5) and streamperf.py (tools/streamperf.py: the Wi-Fi side).
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
: "${KSRC:?set KSRC to a Linux 6.18 source tree}"
OUT=${OUT:-$HERE/out}
CROSS=${CROSS:-aarch64-linux-gnu-}
UAPI=$OUT/uapi/include

bin() {
	mkdir -p "$OUT"
	if [ ! -f "$UAPI/linux/videodev2.h" ]; then
		make -s -C "$KSRC" ARCH=arm64 O="$OUT/khdr" INSTALL_HDR_PATH="$OUT/uapi" headers_install
	fi
	"${CROSS}gcc" -std=gnu11 -O2 -Wall -Wextra -Werror -Wno-unused-parameter -static -s -Wl,--build-id=none \
		-ffile-prefix-map="$HERE"=. -I"$UAPI" -o "$OUT/oqvr-vdec" "$HERE/oqvr-vdec.c"
	if command -v qemu-aarch64 >/dev/null 2>&1; then
		qemu-aarch64 "$OUT/oqvr-vdec" --selftest
	fi
	(cd "$OUT" && sha256sum oqvr-vdec > SHA256SUMS && cat SHA256SUMS)
}

# The test streams. name size rate frames encoder kbit/s; encoders:
#   x264    libx264 veryfast/zerolatency, no B-frames, one IDR per second, average bitrate (no VBV): a plain stream
#   x264hi  libx264 High profile (CABAC), one slice per picture, veryfast/zerolatency, as a hardware encoder emits
#   x264cb  libx264 ultrafast/zerolatency, 32 slices (CAVLC, constrained baseline): WiVRn's software encoder settings
#   x265    libx265 ultrafast/zerolatency, Main, high tier, one slice per picture
# Except x264: one IDR (the encoders run with an infinite GOP), parameter sets repeated, average bitrate capped by a
# 1.1-frame VBV buffer (WiVRn's x264 rate control), single-threaded so the bytes are reproducible. The kbit/s column
# is the encoder request, tuned so the streams land near their nominal rate (the name); REFERENCE.txt lists what
# each stream really carries. Content: the test pattern under temporal noise, so the encoder spends the bitrate.
# 3664x1920 is both 1832x1920 eyes side by side in one stream; 1856x1920 is one eye as WiVRn sends it (per-eye
# streams, width aligned to 64), decoded twice at once. 0.5 s per stream (loop it for longer runs) keeps the
# bundle near 90 MB.
STREAMS="h264-1080p60.h264 1920x1080 60 180 x264 20000
h264-3664x1920p120-200M.h264 3664x1920 120 60 x264hi 212000
h264-3664x1920p120-300M.h264 3664x1920 120 60 x264hi 315000
hevc-3664x1920p120-200M.265 3664x1920 120 60 x265 200000
hevc-3664x1920p120-300M.265 3664x1920 120 60 x265 310000
h264-1856x1920p120-150M.h264 1856x1920 120 60 x264cb 165000
hevc-1856x1920p120-150M.265 1856x1920 120 60 x265 151000"

# one stream: enc NAME SIZE RATE FRAMES ENCODER KBITS
enc() {
	vbv=$(($6 * 11 / ($3 * 10)))
	src="testsrc2=size=$2:rate=$3,noise=alls=60:allf=t"
	case $5 in
	x264)
		src="testsrc2=size=$2:rate=$3"
		set -- "$@" -c:v libx264 -preset veryfast -tune zerolatency -bf 0 -g "$3" -threads 1 -b:v "$6k" ;;
	x264hi)
		set -- "$@" -c:v libx264 -preset veryfast -tune zerolatency -profile:v high -bf 0 -g 600 -threads 1 \
			-b:v "$6k" -maxrate "$6k" -bufsize "${vbv}k" ;;
	x264cb)
		set -- "$@" -c:v libx264 -preset ultrafast -tune zerolatency -profile:v main -x264-params slices=32 \
			-bf 0 -g 600 -threads 1 -b:v "$6k" -maxrate "$6k" -bufsize "${vbv}k" ;;
	x265)
		set -- "$@" -c:v libx265 -preset ultrafast -tune zerolatency -x265-params \
			"bitrate=$6:vbv-maxrate=$6:vbv-bufsize=$vbv:bframes=0:keyint=600:min-keyint=600:scenecut=0:high-tier=1:repeat-headers=1:log-level=error:pools=none:frame-threads=1:wpp=0" ;;
	*) echo "bundle: unknown encoder $5" >&2; return 1 ;;
	esac
	out=$1 frames=$4
	shift 6
	ffmpeg -nostdin -loglevel error -y -f lavfi -i "$src" -frames:v "$frames" "$@" -pix_fmt yuv420p -bitexact \
		"$B/$out"
}

# REFERENCE.txt line: name frames md5 (the format a decode-run checker reads); STREAMS.txt line: name frames, then
# what the stream carries (ffprobe's profile and level, the bitrate at its rate from the file size)
ref() {
	n=$(ffprobe -v error -count_frames -select_streams v:0 -show_entries stream=nb_read_frames -of csv=p=0 "$B/$1")
	m=$(ffmpeg -nostdin -loglevel error -i "$B/$1" -f rawvideo -pix_fmt nv12 - | md5sum | cut -d' ' -f1)
	echo "$1 $n $m"
}

info() {
	pl=$(ffprobe -v error -select_streams v:0 -show_entries stream=profile,level -of csv=p=0 "$B/$1" | tr ' ' '_')
	sz=$(stat -c %s "$B/$1")
	echo "$1 $2 profile,level=$pl mbps=$(awk -v s="$sz" -v n="$2" -v r="$3" 'BEGIN{printf "%.1f", s*8*r/n/1e6}')"
}

bundle() {
	command -v ffmpeg >/dev/null || { echo "bundle: needs ffmpeg (libx264, libx265)" >&2; exit 1; }
	B=$OUT/vdec
	rm -rf "$B"; mkdir -p "$B"
	cp "$OUT/oqvr-vdec" "$B/oqvr-vdec"
	# the network side of the same target: a UDP stream-shaped receive test (python3 on the headset)
	cp "$HERE/../../tools/streamperf.py" "$B/streamperf.py"
	# single-threaded encoders: run them side by side (the wait inside the pipeline's subshell)
	echo "$STREAMS" | {
		while read -r name size rate frames encoder kbits; do
			enc "$name" "$size" "$rate" "$frames" "$encoder" "$kbits" &
		done
		wait
	}
	echo "$STREAMS" | while read -r name size rate frames _; do
		[ -s "$B/$name" ] || { echo "bundle: $name not encoded" >&2; exit 1; }
		ref "$name"
	done > "$B/REFERENCE.txt"
	echo "$STREAMS" | while read -r name _ rate frames _; do info "$name" "$frames" "$rate"; done > "$B/STREAMS.txt"
	# run.sh: correctness. file, fps (0 = as fast as the decoder takes them), coded size hint, the stream's own
	# frame rate (told to the decoder); each stream once with --md5 (which reads every picture on the CPU, so these
	# runs do not time the decoder).
	cat > "$B/VECTORS" <<-EOF
	h264-1080p60.h264 0 1920 1080 60
	h264-3664x1920p120-200M.h264 0 3664 1920 120
	h264-3664x1920p120-300M.h264 0 3664 1920 120
	hevc-3664x1920p120-200M.265 0 3664 1920 120
	hevc-3664x1920p120-300M.265 0 3664 1920 120
	h264-1856x1920p120-150M.h264 0 1856 1920 120
	hevc-1856x1920p120-150M.265 0 1856 1920 120
	EOF
	# rate.sh: timing, no --md5. tag, fps (0 = unpaced), the rate told to the decoder, loops, level to write ("-":
	# as encoded), then one file per decoder run at the same time (two: both eyes).
	cat > "$B/RATES" <<-EOF
	sbs-h264-200-free 0 120 5 - h264-3664x1920p120-200M.h264
	sbs-h264-200-p120 120 120 10 - h264-3664x1920p120-200M.h264
	sbs-h264-300-free 0 120 5 - h264-3664x1920p120-300M.h264
	sbs-h264-300-p120 120 120 10 - h264-3664x1920p120-300M.h264
	sbs-hevc-200-free 0 120 5 - hevc-3664x1920p120-200M.265
	sbs-hevc-200-p120 120 120 10 - hevc-3664x1920p120-200M.265
	sbs-hevc-300-free 0 120 5 - hevc-3664x1920p120-300M.265
	sbs-hevc-300-p120 120 120 10 - hevc-3664x1920p120-300M.265
	eyes-h264-150x2-free 0 120 5 - h264-1856x1920p120-150M.h264 h264-1856x1920p120-150M.h264
	eyes-h264-150x2-p120 120 120 10 - h264-1856x1920p120-150M.h264 h264-1856x1920p120-150M.h264
	eyes-hevc-150x2-free 0 120 5 - hevc-1856x1920p120-150M.265 hevc-1856x1920p120-150M.265
	eyes-hevc-150x2-p120 120 120 10 - hevc-1856x1920p120-150M.265 hevc-1856x1920p120-150M.265
	eyes-hevc-150x2-norate 120 0 10 - hevc-1856x1920p120-150M.265 hevc-1856x1920p120-150M.265
	level-h264-300-p120-L5.2 120 120 10 5.2 h264-3664x1920p120-300M.h264
	level-hevc-300-p120-L6.0 120 120 10 6.0 hevc-3664x1920p120-300M.265
	EOF
	cat > "$B/run.sh" <<-'EOF'
	#!/bin/sh
	# vdec/run.sh: list the video nodes, then decode each VECTORS line once (oqvr-vdec --md5 --expbuf --rate); one second
	# into each decode, the video clock controller's read-only clock-path file (if the kernel has it).
	cd "$(dirname "$0")" || exit 1
	S=/sys/bus/platform/devices/abf0000.clock-controller/oqvr_vdec_mvs0_state
	./oqvr-vdec --list
	while read -r f fps w h r; do
		echo "VDEC_FILE=$f fps=$fps rate=$r"
		./oqvr-vdec --md5 --expbuf --fps "$fps" --rate "$r" -W "$w" -H "$h" --seconds 60 "$f" > oqvr-vdec.out 2>&1 &
		p=$!
		sleep 1
		[ -r "$S" ] && sed 's/^/VDEC_CLK /' "$S"
		wait "$p"
		rc=$?
		cat oqvr-vdec.out
		echo "VDEC_RC=$rc"
	done < VECTORS
	echo VDEC_DONE
	EOF
	cat > "$B/rate.sh" <<-'EOF'
	#!/bin/sh
	# vdec/rate.sh [PREFIX]: the decode timing runs (RATES lines whose tag starts with PREFIX; default all), no
	# --md5. Each file of a line gets its own oqvr-vdec, all started together (two = both eyes at once); after one
	# second the video clock controller's read-only clock-path file (if the kernel has it); then each decoder's
	# output under a VRATE_DEC line. Writes only oqvr-vdec.<n>.out next to this script.
	cd "$(dirname "$0")" || exit 1
	S=/sys/bus/platform/devices/abf0000.clock-controller/oqvr_vdec_mvs0_state
	pre=${1:-}
	while read -r tag fps r loops lv files; do
		case $tag in "$pre"*) ;; *) continue ;; esac
		echo "VRATE_RUN=$tag fps=$fps rate=$r loops=$loops level=$lv files=$files"
		n=0 pids=
		for f in $files; do
			n=$((n + 1))
			sz=$(grep "^$f " SIZES | cut -d' ' -f2)
			set -- --fps "$fps" --loops "$loops" --seconds 60 -W "${sz%x*}" -H "${sz#*x}"
			[ "$r" != 0 ] && set -- "$@" --rate "$r"
			[ "$lv" != - ] && set -- "$@" --level "$lv"
			./oqvr-vdec "$@" "$f" < /dev/null > "oqvr-vdec.$n.out" 2>&1 &
			pids="$pids $!"
		done
		sleep 1
		[ -r "$S" ] && sed 's/^/VRATE_CLK /' "$S"
		n=0
		for p in $pids; do
			n=$((n + 1))
			wait "$p"
			rc=$?
			echo "VRATE_DEC=$n rc=$rc"
			cat "oqvr-vdec.$n.out"
		done
	done < RATES
	echo VRATE_DONE
	EOF
	echo "$STREAMS" | while read -r name size _; do echo "$name $size"; done > "$B/SIZES"
	chmod 755 "$B/run.sh" "$B/rate.sh" "$B/oqvr-vdec" "$B/streamperf.py"
	# paths relative to OUT, as the headset checks them from /tmp/oqvr: sha256sum -c vdec/SHA256SUMS
	(cd "$OUT" && sha256sum vdec/oqvr-vdec vdec/run.sh vdec/rate.sh vdec/streamperf.py vdec/VECTORS vdec/RATES vdec/SIZES \
		vdec/STREAMS.txt vdec/REFERENCE.txt $(sed 's|^\([^ ]*\) .*|vdec/\1|' vdec/REFERENCE.txt) > vdec/SHA256SUMS)
	tar -C "$OUT" --sort=name --owner=0 --group=0 --numeric-owner --mtime='2026-11-07 00:00' -cf "$OUT/oqvr-vdec.tar" vdec
	(cd "$OUT" && sha256sum oqvr-vdec.tar vdec/SHA256SUMS && cat vdec/REFERENCE.txt vdec/STREAMS.txt)
}

case "${1:-bin}" in
bin) bin ;;
bundle) bin; bundle ;;
*) echo "usage: $0 [bin|bundle]" >&2; exit 1 ;;
esac
