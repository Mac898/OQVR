#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Build the Yocto layer with kas in a container pinned by digest (rootless podman or docker).
#   meta-oqvr/build.sh [build]   bitbake oqvr-release (the kas file's target)
#   meta-oqvr/build.sh fetch     download every source the target needs, nothing else
#   meta-oqvr/build.sh parse     parse every recipe (bitbake -p)
#   meta-oqvr/build.sh image     bitbake oqvr-image only
#   meta-oqvr/build.sh shell     a shell in the build environment
# Environment:
#   WORK      kas work directory: the layer checkouts and the bitbake build directory (default meta-oqvr/out/work)
#   CACHE     downloads (CACHE/downloads) and shared state (CACHE/sstate) (default meta-oqvr/out/cache)
#   KAS       the kas-container script (default: fetched at KAS_COMMIT into CACHE/kas and checked by sha256)
#   IMAGE     the kas container image (default: kas 5.5, pinned by digest)
#   BB_NUMBER_THREADS, PARALLEL_MAKE      build parallelism (default from the distro: 2 tasks, -j 3)
#   OQVR_DISK_MIN, OQVR_DISK_HALT         free space below which bitbake stops starting tasks / aborts
#   LAYERS    extra layers, space-separated: DIR, or TREE:PATH for the layer TREE/PATH when it takes sources from
#             elsewhere in TREE. DIR or TREE is mounted read-only in the container, nothing else of its file system.
set -eu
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
# kas-container forwards BB_NUMBER_THREADS and PARALLEL_MAKE itself; the disk limits go in explicitly.
env_args=""
for v in OQVR_DISK_MIN OQVR_DISK_HALT; do
	eval "val=\${$v:-}"
	[ -z "$val" ] || env_args="$env_args -e $v=$val"
done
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
run() { sh "$KAS" ${env_args:+--runtime-args "$env_args"} "$@"; }

case "${1:-build}" in
build) run build "$KASFILE" ;;
fetch) run shell "$KASFILE" -c "bitbake --runall=fetch oqvr-release" ;;
parse) run shell "$KASFILE" -c "bitbake -p" ;;
image) run build --target oqvr-image "$KASFILE" ;;
shell) run shell "$KASFILE" ;;
*) sed -n '3,17p' "$0" >&2; exit 2 ;;
esac
