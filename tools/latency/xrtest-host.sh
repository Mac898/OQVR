#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# oqvr-xrtest for this PC: the OpenXR test scene with the latency strip, run as an application of a WiVRn server.
#
#   xrtest-host.sh build             compile userspace/monado/xrtest/oqvr-xrtest.c for x86_64 in the pinned Debian
#                                    container (rootless podman: gcc, glslang, Vulkan headers); the OpenXR headers
#                                    come from Monado at the commit meta-oqvr's oqvr-monado pins
#   xrtest-host.sh run [ARGS...]     run it against the WiVRn server: ARGS go to oqvr-xrtest (default --seconds 60;
#                                    --timecode FILE: the strip and the frame log for oqvr_lat.py)
#
# oqvr-xrtest loads the runtime library itself (no OpenXR loader). `run` takes it from the runtime manifest
# XR_RUNTIME_JSON (required: the server's openxr_wivrn.json), so it reaches exactly what an application started with
# that XR_RUNTIME_JSON reaches. The server must be running; xrCreateInstance waits until a headset is connected
# (start the scene after the headset shows the connection).
#
# Environment: OUT (default tools/latency/out), MONADO_SRC (a Monado checkout; default OUT/monado, fetched shallow
# when it lacks the commit), IMAGE (the build image), XR_RUNTIME_JSON, OQVR_XRTEST_VULKAN (default the system's
# libvulkan.so.1).
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
XRT=$HERE/../../userspace/monado/xrtest
RECIPE=$HERE/../../meta-oqvr/recipes-oqvr/oqvr-monado/oqvr-monado_git.bb
OUT=${OUT:-$HERE/out}
MONADO_SRC=${MONADO_SRC:-$OUT/monado}
MONADO_URL=https://gitlab.freedesktop.org/monado/monado.git
IMAGE=${IMAGE:-docker.io/library/debian@sha256:e2914ec98e08b24b4cee3cefcb9f90dfb5519f8d215a2ccf0c9a49b10b6e43de}

build() {
	commit=$(sed -n 's/^SRCREV = "\([0-9a-f]*\)"$/\1/p' "$RECIPE")
	[ -n "$commit" ] || { echo "xrtest-host: no SRCREV in $RECIPE" >&2; exit 1; }
	mkdir -p "$OUT/inc"
	if ! git -C "$MONADO_SRC" cat-file -e "$commit^{commit}" 2>/dev/null; then
		git init -q "$MONADO_SRC"
		git -C "$MONADO_SRC" fetch -q --depth 1 "$MONADO_URL" "$commit"
	fi
	rm -rf "$OUT/inc/openxr" "$OUT/src"
	git -C "$MONADO_SRC" archive --format=tar "$commit" src/external/openxr_includes/openxr \
		| tar -x -C "$OUT/inc" --strip-components=3
	mkdir -p "$OUT/src"
	cp "$XRT/oqvr-xrtest.c" "$XRT/oqvr_timecode.h" "$OUT/src/"
	cp -r "$XRT/shaders" "$OUT/src/shaders"
	podman run --rm --pull=missing -v "$OUT":/out "$IMAGE" sh -euc '
		export DEBIAN_FRONTEND=noninteractive LC_ALL=C
		apt-get -qq update && apt-get -qq install -y --no-install-recommends gcc libc6-dev glslang-tools libvulkan-dev >/dev/null
		mkdir -p /out/gen
		glslangValidator -V --target-env vulkan1.0 --vn sky_vert_spv -o /out/gen/v.h /out/src/shaders/sky.vert >/dev/null
		glslangValidator -V --target-env vulkan1.0 --vn sky_frag_spv -o /out/gen/f.h /out/src/shaders/sky.frag >/dev/null
		{ echo "/* generated from shaders/sky.{vert,frag}; do not edit */"; echo "#pragma once"
		  cat /out/gen/v.h /out/gen/f.h; } > /out/gen/shaders_xr.h
		gcc -std=gnu11 -O2 -g0 -Wall -Wextra -Werror -Wno-unused-parameter -Wno-missing-field-initializers \
			-ffile-prefix-map=/out/src=xrtest -I/out/gen -I/out/inc -o /out/oqvr-xrtest /out/src/oqvr-xrtest.c -ldl -lm'
	{
		echo "oqvr-xrtest for x86_64, from userspace/monado/xrtest/oqvr-xrtest.c sha256 $(sha256sum "$XRT/oqvr-xrtest.c" | cut -d' ' -f1)"
		echo "oqvr_timecode.h sha256 $(sha256sum "$XRT/oqvr_timecode.h" | cut -d' ' -f1)"
		echo "OpenXR headers: Monado $commit src/external/openxr_includes"
		echo "image $IMAGE"
		(cd "$OUT" && sha256sum oqvr-xrtest)
	} > "$OUT/BUILD-INFO.txt"
	cat "$OUT/BUILD-INFO.txt"
	"$OUT/oqvr-xrtest" --version
}

run() {
	[ -x "$OUT/oqvr-xrtest" ] || { echo "xrtest-host: no $OUT/oqvr-xrtest (xrtest-host.sh build)" >&2; exit 1; }
	json=${XR_RUNTIME_JSON:-}
	[ -n "$json" ] && [ -f "$json" ] || { echo "xrtest-host: set XR_RUNTIME_JSON to the WiVRn server's openxr_wivrn.json" >&2; exit 1; }
	lib=$(sed -n 's/.*"library_path"[[:space:]]*:[[:space:]]*"\([^"]*\)".*/\1/p' "$json" | head -n 1)
	case "$lib" in
	/*) ;;
	'') echo "xrtest-host: no library_path in $json" >&2; exit 1 ;;
	*) lib=$(dirname "$json")/$lib ;;
	esac
	echo "xrtest-host: runtime $lib (from $json)"
	[ $# -gt 0 ] || set -- --seconds 60
	OQVR_XRTEST_RUNTIME=$lib exec "$OUT/oqvr-xrtest" "$@"
}

case "${1:-}" in
build) build ;;
run) shift; run "$@" ;;
*) sed -n '3,18p' "$0" | sed 's/^# \{0,1\}//'; exit 1 ;;
esac
