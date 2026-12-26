#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Build the Yocto layer with kas in a container pinned by digest (rootless podman or docker).
#   meta-oqvr/build.sh [build]   bitbake oqvr-release (the kas file's target)
#   meta-oqvr/build.sh fetch     download every source the target needs, nothing else
#   meta-oqvr/build.sh parse     parse every recipe (bitbake -p)
#   meta-oqvr/build.sh image     bitbake oqvr-image only
#   meta-oqvr/build.sh shell     a shell in the build environment
#   meta-oqvr/build.sh bitbake ARG...   one bitbake command (a target, -c TASK, -e) in the build environment
#   meta-oqvr/build.sh run CMD...       one command in the build environment (e.g. oe-run-native, a qemu boot)
# Environment:
#   WORK      kas work directory: the layer checkouts and the bitbake build directory (default meta-oqvr/out/work)
#   CACHE     downloads (CACHE/downloads) and shared state (CACHE/sstate) (default meta-oqvr/out/cache)
#   KAS       the kas-container script (default: fetched at KAS_COMMIT into CACHE/kas and checked by sha256)
#   IMAGE     the kas container image (default: kas 5.5, pinned by digest)
#   BB_NUMBER_THREADS, PARALLEL_MAKE      build parallelism (default from the distro: 4 tasks, -j 3)
#   BB_NUMBER_PARSE_THREADS               recipe parsing threads (default BB_NUMBER_THREADS)
#   OQVR_HEAVY_MAKE                       compiler count of the recipes with the biggest compiler processes, which
#             PARALLEL_MAKE does not reach (default -j 4; the C++ ones up to ~3.4 GB each)
#   OQVR_MEMORY_HIGH, OQVR_MEMORY_MAX, OQVR_CPU_WEIGHT   the build's limits (default 16G, 20G, 20): the build runs in
#             a systemd user scope where the kernel reclaims and throttles above MemoryHigh, MemoryMax is the hard
#             limit, and CPUWeight is its CPU share against the desktop's 100. They need rootless podman, systemd
#             --user and its cpu and memory controllers; OQVR_LIMITS=0 builds without them.
#   OQVR_DISK_MIN, OQVR_DISK_HALT         free space below which bitbake stops starting tasks / aborts
#   OQVR_STEAMLINK                        1: Steam Link's driver, libraries and test client in the root image
#   OQVR_WAYVR                            0: no WayVR in the root image (default 1)
#   OQVR_GAMES                            1: the games image's recipes and its launcher in the root image (default 0)
#   LICENSE_FLAGS_ACCEPTED                licence flags the builder accepts (e.g. steamworks-sdk for the games image)
#   OQVR_HANDS                            1: Monado's Mercury hand tracker and ONNX Runtime in the build
#   LAYERS    extra layers, space-separated: DIR, or TREE:PATH for the layer TREE/PATH when it takes sources from
#             elsewhere in TREE. DIR or TREE is mounted read-only in the container, nothing else of its file system.
#   DATA      read-only inputs for an extra layer's recipes that are not part of any layer (e.g. one headset's
#             calibration), space-separated NAME=PATH: the file or directory PATH at /data/NAME in the container.
#             NAME is a relative path ([A-Za-z0-9._-] parts joined by /); the names reach bitbake as OQVR_DATA.
set -eu
# The build's memory and CPU limits: this script runs again inside a systemd user scope that has them, and podman
# puts the container in a sub-cgroup of that scope (--cgroups=split, below), so they cover every compiler.
limits=${OQVR_LIMITS:-1}
case $limits in
0 | 1) ;;
*) echo "error: OQVR_LIMITS=$limits (1 or 0)" >&2; exit 1 ;;
esac
nolimits="OQVR_LIMITS=0 builds without them"
if [ "$limits" = 1 ]; then
	# The engine kas-container picks: docker when it is Docker, otherwise podman.
	engine=${KAS_CONTAINER_ENGINE:-${KAS_DOCKER_ENGINE:-}}
	if [ -z "$engine" ]; then
		engine=podman
		if command -v docker >/dev/null 2>&1 && docker -v 2>/dev/null | grep -q '^Docker'; then engine=docker; fi
	fi
	[ "$engine" = podman ] || { echo "error: the build's limits need podman, not $engine; $nolimits" >&2; exit 1; }
	if [ -z "${OQVR_LIMITS_SCOPE:-}" ]; then
		command -v systemd-run >/dev/null 2>&1 || { echo "error: no systemd-run for the build's limits; $nolimits" >&2; exit 1; }
		systemd-run --user --scope --quiet true 2>/dev/null ||
			{ echo "error: no systemd user manager to run the build in a scope; $nolimits" >&2; exit 1; }
		export OQVR_LIMITS_SCOPE=1
		exec systemd-run --user --scope --quiet -p Delegate=yes -p "MemoryHigh=${OQVR_MEMORY_HIGH:-16G}" \
			-p "MemoryMax=${OQVR_MEMORY_MAX:-20G}" -p "CPUWeight=${OQVR_CPU_WEIGHT:-20}" sh "$0" "$@"
	fi
	cg=/sys/fs/cgroup$(sed -n 's/^0:://p' /proc/self/cgroup)
	mem=$(cat "$cg/memory.max" 2>/dev/null || true)
	case $mem in
	'' | max) echo "error: no memory limit on $cg (no memory controller for systemd --user?); $nolimits" >&2; exit 1 ;;
	esac
	[ -f "$cg/cpu.weight" ] || { echo "error: no CPU weight on $cg (no cpu controller for systemd --user?); $nolimits" >&2; exit 1; }
fi
HERE=$(cd "$(dirname "$0")" && pwd)
WORK=${WORK:-$HERE/out/work}
CACHE=${CACHE:-$HERE/out/cache}
IMAGE=${IMAGE:-ghcr.io/siemens/kas/kas@sha256:9132eaf8c6f924638c70f5718a4594cf4e83f2558c889f772eb03efc8de5e094}
KAS_COMMIT=77468d740732cbe992d7e34b5f645d39b3e186aa   # kas 5.5
KAS_SHA256=7a8186f18d14ec6bec3f8d5188eba7a60f1ef4b5587af15917527588cc7d738a
KASFILE=$HERE/kas/oqvr.yml

mkdir -p "$WORK" "$CACHE/downloads" "$CACHE/sstate"
if [ -z "${KAS:-}" ]; then
	KAS=$CACHE/kas/kas-container-$KAS_COMMIT
	if [ ! -f "$KAS" ]; then
		mkdir -p "$CACHE/kas"
		curl -sfL -o "$KAS.part" "https://raw.githubusercontent.com/siemens/kas/$KAS_COMMIT/kas-container"
		mv "$KAS.part" "$KAS"
	fi
	echo "$KAS_SHA256  $KAS" | sha256sum -c >/dev/null 2>&1 || { echo "error: $KAS is not $KAS_SHA256" >&2; exit 1; }
fi

export KAS_CONTAINER_IMAGE="$IMAGE" KAS_WORK_DIR="$WORK" DL_DIR="$CACHE/downloads" SSTATE_DIR="$CACHE/sstate"
# kas-container forwards BB_NUMBER_THREADS and PARALLEL_MAKE itself; the disk limits and switches go in explicitly.
env_args=""
for v in OQVR_DISK_MIN OQVR_DISK_HALT OQVR_STEAMLINK OQVR_WAYVR OQVR_GAMES OQVR_HANDS LICENSE_FLAGS_ACCEPTED BB_NUMBER_PARSE_THREADS; do
	eval "val=\${$v:-}"
	[ -z "$val" ] || env_args="$env_args -e $v=$val"
done
# By name only, its value has a space ("-j 8"): the engine takes it from the environment.
[ -z "${OQVR_HEAVY_MAKE:-}" ] || { export OQVR_HEAVY_MAKE; env_args="$env_args -e OQVR_HEAVY_MAKE"; }
# Each extra layer's tree read-only at /layers/<n>/; the layers reach BBLAYERS through OQVR_LAYERS (kas/oqvr.yml).
# A tree that is not a whole git work tree hides its commit from the container: OQVR_LAYER_REVS carries it.
n=0
layers=""
revs=""
for ent in ${LAYERS:-}; do
	case $ent in
	*:*) tree=$(cd "${ent%%:*}" && pwd -P); l=$(cd "$tree/${ent#*:}" && pwd -P) ;;
	*) l=$(cd "$ent" && pwd -P); tree=$l ;;
	esac
	case $l in "$tree" | "$tree"/*) ;; *) echo "error: $l is not inside $tree" >&2; exit 1 ;; esac
	[ -f "$l/conf/layer.conf" ] || { echo "error: $l is not a layer (no conf/layer.conf)" >&2; exit 1; }
	env_args="$env_args -v $tree:/layers/$n:ro"
	l=/layers/$n${l#"$tree"}
	layers="$layers:$l"
	if rev=$(git -C "$tree" rev-parse HEAD 2>/dev/null); then
		dirty=0
		git -C "$tree" diff --quiet HEAD -- . || dirty=1
		revs="$revs,$l=$rev:$dirty"
	fi
	n=$((n + 1))
done
[ -z "$layers" ] || env_args="$env_args -e OQVR_LAYERS=${layers#:} -e OQVR_LAYER_REVS=${revs#,}"
# Each DATA entry read-only at /data/NAME; never inside a layer, the downloads or the shared state.
names=""
for ent in ${DATA:-}; do
	name=${ent%%=*}
	path=${ent#*=}
	case $ent in *=*) ;; *) echo "error: DATA entry $ent is not NAME=PATH" >&2; exit 1 ;; esac
	if ! printf '%s\n' "$name" | grep -Eqx '[A-Za-z0-9_-][A-Za-z0-9._-]*(/[A-Za-z0-9_-][A-Za-z0-9._-]*)*'; then
		echo "error: DATA name $name: relative path of [A-Za-z0-9._-] parts, none starting with ." >&2
		exit 1
	fi
	[ -e "$path" ] || { echo "error: DATA $name: no $path" >&2; exit 1; }
	path=$(cd "$(dirname "$path")" && pwd -P)/$(basename "$path")
	case ",$names," in *",$name,"*) echo "error: DATA name $name given twice" >&2; exit 1 ;; esac
	env_args="$env_args -v $path:/data/$name:ro"
	names="$names,$name"
done
[ -z "$names" ] || env_args="$env_args -e OQVR_DATA=${names#,}"
[ "$limits" = 0 ] || env_args="$env_args --cgroups=split"
run() { sh "$KAS" ${env_args:+--runtime-args "$env_args"} "$@"; }

case "${1:-build}" in
build) run build "$KASFILE" ;;
fetch) run shell "$KASFILE" -c "bitbake --runall=fetch oqvr-release" ;;
parse) run shell "$KASFILE" -c "bitbake -p" ;;
image) run build --target oqvr-image "$KASFILE" ;;
shell) run shell "$KASFILE" ;;
bitbake) shift; run shell "$KASFILE" -c "bitbake $*" ;;
run) shift; run shell "$KASFILE" -c "$*" ;;
*) sed -n '3,30p' "$0" >&2; exit 2 ;;
esac
