#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# build.sh: the kexec loader and its two helper modules for every Quest 2 Android kernel group in groups.json,
# built from the published downstream kernel source, as the loader map the APK takes (apk/build.sh LOADER_BUILD_MAP).
#
#   loader/build.sh --out DIR [--work DIR] [--kernel-git DIR] [--reference DIR] [--reviewed FILE] [--jobs N]
#                   [GROUP ...]
#
#   --out DIR        new directory (refused if it exists): loaders.json, SHA256SUMS, BUILD-INFO.txt and per group
#                    <group>/{quest_kexec,ion_secmap,marker_read}.ko, crcs.txt, config, build.log
#   --work DIR       scratch space: the kernel worktree, one output tree and module build directory per group
#                    (default DIR.work next to --out; reused, about 2 GB)
#   --kernel-git DIR a bare git repository used as the kernel source cache (default WORK/kernel.git; made if missing,
#                    origin = groups.json's kernel_source.repo). Each group's build_commit is fetched if missing
#   --reference DIR  an existing clone of the kernel source to borrow objects from (git alternates), saves the download
#   --reviewed FILE  sha256 lines of loader and helper builds that passed review (default loader/reviewed.sha256):
#                    loaders.json marks a group "reviewed" only for listed binaries, else "pending"
#   --jobs N         make -j (default 6)
#   GROUP ...        build only these groups (default: all, in groups.json order)
#
# Per group, one at a time: check out build_commit; Meta's config recipe (merge oculus_kona_defconfig and
# oculus_hollywood_defconfig, olddefconfig); make prepare, the objects in kernel-exports.txt and modules_prepare;
# read those objects' __crc_* symbols into Module.symvers; copy module/ with the group's qkx_releases.h (its
# known_releases); build the three modules (clang, ld.lld; -DQKX_ENABLE_EXPERIMENTAL_JUMP; debug paths mapped to
# /loader-build so the result does not depend on where it was built). Then groups.py checks the loader's imports
# against the group's CRC set and module_layout CRC and its vermagic against the release prefix; any difference,
# a module import without a CRC or a build warning stops the build.
#
# Needs: git, make, clang, ld.lld, llvm-nm, an aarch64-linux-gnu- binutils, flex, bison, bc, python3, modinfo, and
# network access to the kernel source unless the cache already holds every build_commit. No root.
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
GROUPS=$HERE/groups.json
OUT= WORK= KGIT= REF= JOBS=6
REVIEWED=$HERE/reviewed.sha256
die() { echo "loader/build.sh: $*" >&2; exit 1; }
while [ $# -gt 0 ]; do
	case $1 in
	--out) OUT=$2; shift 2 ;;
	--work) WORK=$2; shift 2 ;;
	--kernel-git) KGIT=$2; shift 2 ;;
	--reference) REF=$2; shift 2 ;;
	--reviewed) REVIEWED=$2; shift 2 ;;
	--jobs) JOBS=$2; shift 2 ;;
	-h|--help) sed -n '3,30p' "$0"; exit 0 ;;
	-*) die "unknown option $1" ;;
	*) break ;;
	esac
done
[ -n "$OUT" ] || die "--out DIR is required"
[ ! -e "$OUT" ] || die "$OUT exists"
case $JOBS in *[!0-9]*|'') die "--jobs needs a number" ;; esac
for t in git make clang ld.lld llvm-nm aarch64-linux-gnu-as aarch64-linux-gnu-objcopy flex bison bc python3 modinfo; do
	command -v $t > /dev/null || die "$t not found"
done
PY="python3 -I $HERE/groups.py"
LIST=$($PY list "$GROUPS" "$@")
mkdir -p "$OUT"
OUT=$(cd "$OUT" && pwd)
WORK=${WORK:-$OUT.work}
mkdir -p "$WORK"
WORK=$(cd "$WORK" && pwd)
KGIT=${KGIT:-$WORK/kernel.git}
REPO=$($PY source "$GROUPS" | awk '$1 == "repo" {print $2}')
BRANCH=$($PY source "$GROUPS" | awk '$1 == "branch" {print $2}')
CONFIGS=$($PY source "$GROUPS" | awk '$1 == "config" {print $2}')

# The kernel source cache and one worktree in WORK.
if [ ! -d "$KGIT" ]; then
	git init -q --bare "$KGIT"
	git -C "$KGIT" remote add origin "$REPO"
fi
KGIT=$(cd "$KGIT" && pwd)
if [ -n "$REF" ]; then
	R=$(cd "$REF" && git rev-parse --path-format=absolute --git-common-dir)/objects
	[ -d "$R" ] || die "--reference $REF has no git objects"
	grep -qxF "$R" "$KGIT/objects/info/alternates" 2>/dev/null || echo "$R" >> "$KGIT/objects/info/alternates"
fi
echo "$LIST" | while read -r g c; do
	git -C "$KGIT" cat-file -e "$c^{commit}" 2>/dev/null && continue
	echo "fetching $c ($g)"
	git -C "$KGIT" fetch -q origin "$c" 2>/dev/null ||
		git -C "$KGIT" fetch -q origin "+refs/heads/$BRANCH:refs/heads/$BRANCH" || die "fetch from $REPO failed"
	git -C "$KGIT" cat-file -e "$c^{commit}" 2>/dev/null || die "$REPO has no commit $c"
done
S=$WORK/ksrc
git -C "$KGIT" worktree prune
[ -e "$S/.git" ] || git -C "$KGIT" worktree add -q --detach "$S" "$(echo "$LIST" | head -n 1 | cut -d' ' -f2)"

MAP=/loader-build
KM="make -C $S ARCH=arm64 CC=clang LD=ld.lld HOSTCC=clang CROSS_COMPILE=aarch64-linux-gnu- CLANG_TRIPLE=aarch64-linux-gnu- LOCALVERSION="
echo "$LIST" | while read -r g c; do
	echo "== $g: $c"
	git -C "$S" checkout -q -f --detach "$c"
	git -C "$S" clean -q -fdx
	O=$WORK/kout-$g
	M=$WORK/mod-$g
	L=$WORK/log-$g
	rm -rf "$O" "$M"
	mkdir -p "$O" "$M"
	set --
	for f in $CONFIGS; do set -- "$@" "$S/$f"; done
	(
		cd "$O" &&
		sh "$S/scripts/kconfig/merge_config.sh" -m -O "$O" "$@" &&
		$KM O="$O" olddefconfig &&
		$KM O="$O" -j"$JOBS" prepare &&
		$KM O="$O" -j"$JOBS" $(grep -v '^#' "$HERE/kernel-exports.txt") &&
		$KM O="$O" -j"$JOBS" modules_prepare
	) > "$L.kernel" 2>&1 || { tail -n 30 "$L.kernel"; die "$g: kernel preparation failed (log $L.kernel)"; }
	(cd "$O" && for o in $(grep -v '^#' "$HERE/kernel-exports.txt"); do
		llvm-nm "$o" | awk '$3 ~ /^__crc_/ {sub("__crc_", "", $3); printf "0x%s\t%s\tvmlinux\tEXPORT_SYMBOL\n", substr($1, length($1) - 7), $3}'
	done) | sort -k2,2 -u > "$O/Module.symvers"
	for f in "$HERE"/module/*.c "$HERE"/module/*.h "$HERE"/module/*.S "$HERE"/module/Makefile; do cp "$f" "$M/"; done
	$PY releases "$GROUPS" "$g" > "$M/qkx_releases.h"
	$KM O="$O" M="$M" KSRC="$S" KCFLAGS="-fdebug-prefix-map=$WORK=$MAP" \
		KAFLAGS="-Wa,--debug-prefix-map=$WORK=$MAP" modules > "$L.modules" 2>&1 ||
		{ tail -n 30 "$L.modules"; die "$g: module build failed (log $L.modules)"; }
	! grep -iE 'undefined!|warning' "$L.modules" || die "$g: module build has warnings or imports without a CRC (add the exporting object to kernel-exports.txt)"
	$PY check "$GROUPS" "$g" "$M"
	D=$OUT/$g
	mkdir -p "$D"
	cp "$M/quest_kexec.ko" "$M/ion_secmap.ko" "$M/marker_read.ko" "$M/crcs.txt" "$D/"
	cp "$O/.config" "$D/config"
	sed "s#$WORK#$MAP#g" "$L.modules" > "$D/build.log"
	if grep -qF "$WORK" "$D/quest_kexec.ko" "$D/ion_secmap.ko" "$D/marker_read.ko"; then
		echo "loader/build.sh: note: $g: a module still names the work directory"
	fi
done

REV=$(git -C "$HERE" rev-parse HEAD 2>/dev/null || echo unknown)
[ -z "$(git -C "$HERE" status --porcelain -- . 2>/dev/null)" ] || REV="$REV (loader/ modified)"
$PY map "$GROUPS" "$OUT" "$REVIEWED" "$REV"
(cd "$OUT" && find . -name '*.ko' -o -name loaders.json | sed 's#^\./##' | sort | xargs sha256sum > SHA256SUMS)
{
	echo "source $REV"
	echo "groups.json $(sha256sum < "$GROUPS" | cut -c1-64)"
	echo "kernel $REPO"
	echo "$LIST" | sed 's/^/build /'
	echo "clang $(clang --version | head -n 1)"
	echo "ld.lld $(ld.lld --version | head -n 1)"
	echo "binutils $(aarch64-linux-gnu-as --version | head -n 1)"
} > "$OUT/BUILD-INFO.txt"
cat "$OUT/SHA256SUMS"
