#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0
#
# Build the Oculus Quest 2 (hollywood) mainline kernel: apply the patch series
# in kernel/patches/ and a tail (kernel/patches-release/, or patches-debug/) to Linux v6.18.55
# with git am, configure it with the quest2 config fragments and build Image,
# the hollywood DTBs and the modules.
#
# Needs: git, make, a cross toolchain for arm64 (or LLVM=1), the usual kernel
# build dependencies (bc, bison, flex, libssl-dev, libelf-dev, ...), and for
# --fetch/--tarball network access to kernel.org. No root needed.

set -euo pipefail

BASE_TAG=v6.18.55
BASE_VERSION=6.18.55
STABLE_GIT=https://git.kernel.org/pub/scm/linux/kernel/git/stable/linux.git
TARBALL_URL=https://cdn.kernel.org/pub/linux/kernel/v6.x/linux-${BASE_VERSION}.tar.xz
DTB=qcom/sm8250-oculus-hollywood.dtb
# For a start from the boot loader (kernel/cold/), not used by the app
COLD_DTBS="qcom/sm8250-oculus-hollywood-cold.dtb qcom/sm8250-oculus-hollywood-cold-shell.dtb"

HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)

usage() {
	cat <<EOF
Usage: $0 (--src DIR | --fetch DIR | --tarball DIR) [options]

Source (exactly one):
  --src DIR       existing Linux git checkout that has the tag $BASE_TAG
                  (e.g. linux-stable). Its working tree must be clean; a new
                  branch is created at $BASE_TAG and the patches are applied
                  there.
  --fetch DIR     shallow-clone tag $BASE_TAG from git.kernel.org into DIR
                  (must not exist yet).
  --tarball DIR   download linux-$BASE_VERSION.tar.xz from kernel.org, unpack
                  it into DIR (must not exist yet) and make it a git repository.

Options:
  --out DIR       output directory (default: ./out). Gets Image, the DTB,
                  .config, System.map, modules/ and the build tree build/.
  --obj DIR       build tree (default: OUT/build).
  --config FILE   start from this complete .config (make olddefconfig)
                  instead of defconfig plus the quest2 fragments; use it to
                  rebuild a kernel whose tested .config is kept as a file.
  --jobs N        parallel make jobs (default: nproc).
  --debug         apply kernel/patches-debug/ with quest2-diag.config instead of
                  kernel/patches-release/ with quest2-release.config.
                  This is the kernel tested on the device and built into the
                  beta images; its .config is the tested configuration.
  --branch NAME   branch to create in the source tree
                  (default: quest2-$BASE_VERSION, or quest2-$BASE_VERSION-debug).
  --no-apply      do not create a branch or apply patches; build the tree as it
                  is checked out (it must already carry the series).
  -h, --help      this text.

Toolchain (environment):
  CROSS_COMPILE   GNU cross prefix (default: aarch64-linux-gnu- unless LLVM is set)
  LLVM=1          build with clang/LLVM instead
EOF
}

die() { echo "build.sh: $*" >&2; exit 1; }

SRC= FETCH= TARBALL= OUT=$PWD/out OBJ= CONFIG= JOBS=$(nproc 2>/dev/null || echo 4)
DEBUG=0 BRANCH= APPLY=1

while [ $# -gt 0 ]; do
	case "$1" in
	--src) SRC=${2:?}; shift 2 ;;
	--fetch) FETCH=${2:?}; shift 2 ;;
	--tarball) TARBALL=${2:?}; shift 2 ;;
	--out) OUT=${2:?}; shift 2 ;;
	--obj) OBJ=${2:?}; shift 2 ;;
	--config) CONFIG=${2:?}; shift 2 ;;
	--jobs|-j) JOBS=${2:?}; shift 2 ;;
	--debug) DEBUG=1; shift ;;
	--branch) BRANCH=${2:?}; shift 2 ;;
	--no-apply) APPLY=0; shift ;;
	-h|--help) usage; exit 0 ;;
	*) usage >&2; die "unknown argument: $1" ;;
	esac
done

n=0
[ -n "$SRC" ] && n=$((n + 1))
[ -n "$FETCH" ] && n=$((n + 1))
[ -n "$TARBALL" ] && n=$((n + 1))
[ "$n" -eq 1 ] || { usage >&2; die "give exactly one of --src, --fetch, --tarball"; }
case "$JOBS" in ''|*[!0-9]*) die "--jobs needs a number" ;; esac
if [ -n "$CONFIG" ]; then
	[ -f "$CONFIG" ] || die "--config $CONFIG: no such file"
	CONFIG=$(cd "$(dirname "$CONFIG")" && pwd)/$(basename "$CONFIG")
fi

TAIL=patches-release TAIL_CONFIG=quest2-release.config
[ "$DEBUG" -eq 1 ] && TAIL=patches-debug TAIL_CONFIG=quest2-diag.config

if [ -z "$BRANCH" ]; then
	BRANCH=quest2-$BASE_VERSION
	[ "$DEBUG" -eq 1 ] && BRANCH=$BRANCH-debug
fi

# git am needs a committer identity; use a neutral one only if none is set.
git_am() {
	if git -C "$SRC" config user.email >/dev/null 2>&1; then
		git -C "$SRC" am "$@"
	else
		git -C "$SRC" -c user.name="quest2 build" -c user.email="build@localhost" \
			am "$@"
	fi
}

# --- get the source --------------------------------------------------------

if [ -n "$FETCH" ]; then
	[ -e "$FETCH" ] && die "$FETCH already exists"
	echo ">> cloning $BASE_TAG from $STABLE_GIT into $FETCH"
	git clone --depth 1 --branch "$BASE_TAG" "$STABLE_GIT" "$FETCH"
	SRC=$FETCH
elif [ -n "$TARBALL" ]; then
	[ -e "$TARBALL" ] && die "$TARBALL already exists"
	mkdir -p "$TARBALL"
	echo ">> downloading $TARBALL_URL"
	if command -v curl >/dev/null 2>&1; then
		curl -fL "$TARBALL_URL" | tar -xJ --strip-components=1 -C "$TARBALL"
	else
		wget -O- "$TARBALL_URL" | tar -xJ --strip-components=1 -C "$TARBALL"
	fi
	git -C "$TARBALL" init -q
	git -C "$TARBALL" add -A
	git -C "$TARBALL" -c user.name="quest2 build" -c user.email="build@localhost" \
		commit -q -m "Linux $BASE_VERSION (from $TARBALL_URL)"
	git -C "$TARBALL" tag "$BASE_TAG"
	SRC=$TARBALL
fi

SRC=$(cd "$SRC" && pwd)
[ -f "$SRC/Makefile" ] && [ -d "$SRC/arch/arm64" ] || die "$SRC is not a Linux source tree"
git -C "$SRC" rev-parse --git-dir >/dev/null 2>&1 || die "$SRC is not a git repository"

# --- apply the series --------------------------------------------------------

apply_series() {
	local dir=$1 p
	[ -f "$dir/series" ] || die "$dir/series not found"
	while read -r p; do
		case "$p" in ''|'#'*) continue ;; esac
		[ -f "$dir/$p" ] || die "$dir/$p not found"
		git_am "$dir/$p" || die "git am failed on $p (run 'git -C $SRC am --abort' to undo)"
	done < "$dir/series"
}

if [ "$APPLY" -eq 1 ]; then
	[ -z "$(git -C "$SRC" status --porcelain --untracked-files=no)" ] ||
		die "$SRC has uncommitted changes"
	git -C "$SRC" rev-parse -q --verify "refs/tags/$BASE_TAG^{commit}" >/dev/null ||
		die "$SRC has no tag $BASE_TAG (git fetch it from $STABLE_GIT)"
	git -C "$SRC" rev-parse -q --verify "refs/heads/$BRANCH" >/dev/null &&
		die "branch $BRANCH already exists in $SRC (use --branch NAME, or --no-apply to build it)"
	echo ">> creating branch $BRANCH at $BASE_TAG in $SRC"
	git -C "$SRC" checkout -q -b "$BRANCH" "$BASE_TAG"
	echo ">> applying kernel/patches"
	apply_series "$HERE/patches"
	echo ">> applying kernel/$TAIL"
	apply_series "$HERE/$TAIL"
fi

[ -f "$SRC/arch/arm64/configs/quest2.config" ] ||
	die "$SRC does not carry the quest2 series (arch/arm64/configs/quest2.config missing)"
[ -f "$SRC/arch/arm64/configs/$TAIL_CONFIG" ] ||
	die "$SRC does not carry kernel/$TAIL (arch/arm64/configs/$TAIL_CONFIG missing)"

# --- configure and build -----------------------------------------------------

FRAGMENTS="quest2.config $TAIL_CONFIG quest2-iter.config quest2-gpu.config quest2-smmu.config quest2-audio.config quest2-bt.config"

mkdir -p "$OUT"
OUT=$(cd "$OUT" && pwd)
[ -n "$OBJ" ] || OBJ=$OUT/build
mkdir -p "$OBJ"
OBJ=$(cd "$OBJ" && pwd)

MAKEARGS=(-C "$SRC" O="$OBJ" ARCH=arm64 -j"$JOBS")
if [ -n "${LLVM:-}" ]; then
	MAKEARGS+=(LLVM="$LLVM")
	[ -n "${CROSS_COMPILE:-}" ] && MAKEARGS+=(CROSS_COMPILE="$CROSS_COMPILE")
else
	MAKEARGS+=(CROSS_COMPILE="${CROSS_COMPILE:-aarch64-linux-gnu-}")
fi

if [ -n "$CONFIG" ]; then
	echo ">> configuring: $CONFIG (olddefconfig)"
	cp "$CONFIG" "$OBJ/.config"
	make "${MAKEARGS[@]}" olddefconfig
else
	echo ">> configuring: defconfig $FRAGMENTS"
	# shellcheck disable=SC2086 # FRAGMENTS is a list of make targets
	make "${MAKEARGS[@]}" defconfig $FRAGMENTS
fi
sh "$HERE/check-config.sh" "${TAIL#patches-}" "$OBJ/.config"

echo ">> building Image, $DTB $COLD_DTBS and modules"
# shellcheck disable=SC2086 # COLD_DTBS is a list of make targets
make "${MAKEARGS[@]}" Image "$DTB" $COLD_DTBS modules

rm -rf "$OUT/modules"
make "${MAKEARGS[@]}" INSTALL_MOD_PATH="$OUT/modules" INSTALL_MOD_STRIP=1 modules_install

cp "$OBJ/arch/arm64/boot/Image" "$OUT/Image"
for d in $DTB $COLD_DTBS; do cp "$OBJ/arch/arm64/boot/dts/$d" "$OUT/"; done
cp "$OBJ/.config" "$OUT/config"
cp "$OBJ/System.map" "$OUT/System.map"

release=$(make -s "${MAKEARGS[@]}" kernelrelease 2>/dev/null || true)
echo
echo ">> done: $release"
echo "   $OUT/Image"
echo "   $OUT/$(basename "$DTB")"
echo "   $OUT/modules/lib/modules/$release"
