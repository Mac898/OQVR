#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# build.sh: the open-quest-vr APK in a pinned Debian container (rootless podman), then a host check of every entry.
#
#   [OUT=dir] [ROOTFS=rootfs.sqfs] [VERSIONS=versions.json] [KEYSTORE=keystore.p12 KS_PASS=passfile] apk/build.sh
#
#   OUT        output directory (default apk/out): open-quest-vr.apk, .sha256, entries.json, handoff-manifest.json,
#              BUILD-INFO.txt, signer-cert.sha256, oqvr-volume.bin (the volume tool as built in the container, which
#              the APK must carry byte for byte); test-key/ when no KEYSTORE is given
#   ROOTFS     the release root image (meta-oqvr oqvr-image) to carry as assets/qkx/rootfs.sqfs, stored, 4 KiB aligned
#   VERSIONS   the pre-approved Android versions list (default: apk/versions.json)
#   FIRMWARE   the firmware files Linux loads, for the app's scan and copy of the headset's own (`oqvr-firmware 1`,
#              then `fw NAME SHA256` lines, NAME relative to the firmware directory, and `bt SHA256` lines, the
#              Bluetooth patch and NVM digests the kernel was tested with; firmware_list.py makes one).
#              Default apk/firmware.txt, the list for the kernel the release ships; FIRMWARE= (empty) builds without
#              one, and the scan then only lists what it finds
#   KEYSTORE   a PKCS#12 signing key and KS_PASS a file holding its password. The release key is its owner's and
#              never enters a repository. Without one, a test key is made once in OUT/test-key and reused (an APK
#              signed with it must be uninstalled before one signed with another key can be installed)
#   BOOT       a directory with the Launch's boot files: kernel.img (the Linux Image), initramfs.img, boot.dtb
#              (with the handoff's reservations and /chosen's initrd range sized for the initramfs plus USER_SLOT),
#              loader-params.txt (one line: the loader's parameters) and the kexec loader with its two helper modules
#              (ion_secmap.ko, marker_read.ko, built for the same kernel): either several, one set per Android kernel
#              group (the map picks by `uname -r`), as loaders.json plus loaders/<group>.ko and helpers/<group>/, or
#              from a kernel build's map (LOADER_BUILD_MAP), or one, as quest_kexec.ko, marker_read.ko and
#              ion_secmap.ko (its map is made from LOADER_KERNELS or the versions list's rows with loader "default").
#              See loader_map.py. Without it the app cannot launch
#   LOADER_BUILD_MAP  a kernel build's loader directory (its loaders.json, schema 1, and <group>/quest_kexec.ko,
#              ion_secmap.ko, marker_read.ko, or each at the map's asset path): the loaders and helpers come from there, each group's review must have
#              passed; ALLOW_UNREVIEWED=1 for a development build (the map then names the unreviewed groups)
#   LOADER_KERNELS  with one loader: the `uname -r` patterns it is for (PATTERN[=PROC_VERSION_SHA256], spaces between)
#   USER_SLOT  bytes kept after the initramfs for the user's settings (default 32768)
#   RELEASE=1  a release: KEYSTORE and KS_PASS are required, must lie outside any git work tree and outside OUT, must
#              not be readable by group or others, and RELEASE_SIGNER (the release certificate's sha256, as
#              `keytool -list -v` or `apksigner verify --print-certs` print it) must equal the signer of the result
#   VERSION_CODE, VERSION_NAME   the app's version (default 1, 0.0.0-dev)
#   APK_PACKAGE  the app's package name (default org.openquestvr.userspace, the release's; a release build takes no
#              other). Another name (e.g. org.openquestvr.userspace.dev) installs beside the release: aapt renames
#              the manifest's package (the Java package stays), and the `PKG=` line of launch.sh and userfiles.sh,
#              the name their path checks and the loader's apk_package use, is set to it here at build time
#   APK_LABEL  the app's label for another package (default: the manifest's), letters, digits, spaces and ().-
#   IMAGE, DEBIAN_SNAPSHOT       the container (Debian 11 by digest) and its package snapshot
#
# Debian 11 is the newest Debian that packages dx and the platform android.jar; the snapshot keeps it buildable.
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
OUT=${OUT:-$HERE/out}
IMAGE=${IMAGE:-docker.io/library/debian@sha256:c0a2ad73611131275b0e9a2e7544cfe3725f4268d4085d8c6f61fdd55aef7917}
DEBIAN_SNAPSHOT=${DEBIAN_SNAPSHOT-20260824T000000Z}
USER_SLOT=${USER_SLOT:-32768}
FIRMWARE=${FIRMWARE-$HERE/firmware.txt}
RELEASE_PACKAGE=org.openquestvr.userspace
APK_PACKAGE=${APK_PACKAGE:-$RELEASE_PACKAGE}
APK_LABEL=${APK_LABEL:-}
# (the case first: grep -x would accept a value of several lines if one of them matched)
case $APK_PACKAGE in *[!a-z0-9_.]*) APK_PACKAGE=- ;; esac
echo "$APK_PACKAGE" | grep -Eqx '[a-z][a-z0-9_]*(\.[a-z0-9_]+)+' && [ ${#APK_PACKAGE} -le 128 ] ||
	{ echo "build.sh: APK_PACKAGE is not a package name"; exit 1; }
case $APK_LABEL in *[!A-Za-z0-9\ \(\).-]*) APK_LABEL=-bad ;; esac
[ -z "$APK_LABEL" ] || echo "$APK_LABEL" | grep -Eqx '[A-Za-z0-9][A-Za-z0-9 ().-]{0,47}' ||
	{ echo "build.sh: APK_LABEL may hold only letters, digits, spaces and ().- (at most 48)"; exit 1; }
[ "${RELEASE:-}" != 1 ] || { [ "$APK_PACKAGE" = "$RELEASE_PACKAGE" ] && [ -z "$APK_LABEL" ]; } ||
	{ echo "build.sh: a release is $RELEASE_PACKAGE with its own label only"; exit 1; }
mkdir -p "$OUT"
OUT=$(cd "$OUT" && pwd)
KEYKIND=given
if [ "${RELEASE:-}" = 1 ]; then
	"$HERE/release-key-check.sh" "${KEYSTORE:-}" "${KS_PASS:-}" "$OUT" "${RELEASE_SIGNER:-}"
	KEYKIND=release
fi
rm -f "$OUT/open-quest-vr.apk" "$OUT/open-quest-vr.apk.sha256" "$OUT/entries.json" "$OUT/handoff-manifest.json" \
	"$OUT/oqvr-volume.bin"

# The root scripts as the APK carries them: the package substituted into the one `PKG=` line of each script that
# checks paths against it (the source names the release package), the others as they are.
BIN=$OUT/bin-staged
rm -rf "$BIN"
mkdir -p "$BIN"
for s in launch.sh after.sh collect.sh userfiles.sh wifinets.sh store.sh; do
	case $s in
	launch.sh | userfiles.sh)
		[ "$(grep -c '^PKG=' "$HERE/$s")" = 1 ] && [ "$(grep -cxF "PKG=$RELEASE_PACKAGE" "$HERE/$s")" = 1 ] ||
			{ echo "build.sh: $s has no single PKG=$RELEASE_PACKAGE line"; exit 1; }
		sed "s/^PKG=$RELEASE_PACKAGE\$/PKG=$APK_PACKAGE/" "$HERE/$s" > "$BIN/$s"
		[ "$(grep -c '^PKG=' "$BIN/$s")" = 1 ] && [ "$(grep -cxF "PKG=$APK_PACKAGE" "$BIN/$s")" = 1 ] ||
			{ echo "build.sh: $s: the package was not substituted"; exit 1; } ;;
	*) cp "$HERE/$s" "$BIN/$s" ;;
	esac
done

set -- -v "$BIN":/in/bin:ro
STAGE=$OUT/boot-staged
rm -rf "$STAGE"
if [ -n "${BOOT:-}" ]; then
	# The boot files and the loader map, checked and staged (every loader against the map's sha256).
	python3 -I "$HERE/loader_map.py" "$BOOT" "$STAGE" --versions "${VERSIONS:-$HERE/versions.json}" \
		${LOADER_KERNELS:+--kernels "$LOADER_KERNELS"} ${LOADER_BUILD_MAP:+--build-map "$LOADER_BUILD_MAP"} \
		${ALLOW_UNREVIEWED:+--allow-unreviewed}
	set -- "$@" -v "$STAGE":/in/boot:ro
fi
if [ -n "${ROOTFS:-}" ]; then
	[ -f "$ROOTFS" ] || { echo "build.sh: no root image at $ROOTFS"; exit 1; }
	set -- "$@" -v "$(cd "$(dirname "$ROOTFS")" && pwd)/$(basename "$ROOTFS")":/in/rootfs.sqfs:ro
fi
if [ -n "${VERSIONS:-}" ]; then
	python3 -I -c 'import json,sys; v=json.load(open(sys.argv[1])); assert v["format"]=="open-quest-vr-versions" and isinstance(v["approved"],list) and v["untested_warning"]' "$VERSIONS"
	set -- "$@" -v "$(cd "$(dirname "$VERSIONS")" && pwd)/$(basename "$VERSIONS")":/in/versions.json:ro -e VERSIONS_IN=/in/versions.json
fi
if [ -n "${FIRMWARE:-}" ]; then
	python3 -I -c 'import re,sys; t=open(sys.argv[1]).read().splitlines(); assert t[0]=="oqvr-firmware 1" and all(re.fullmatch(r"fw [A-Za-z0-9_./-]+ [0-9a-f]{64}|bt [0-9a-f]{64}", l) for l in t[1:])' "$FIRMWARE"
	set -- "$@" -v "$(cd "$(dirname "$FIRMWARE")" && pwd)/$(basename "$FIRMWARE")":/in/firmware.txt:ro
fi
if [ -n "${KEYSTORE:-}" ]; then
	[ -f "$KEYSTORE" ] && [ -f "${KS_PASS:-}" ] || { echo "build.sh: KEYSTORE needs KS_PASS (a file with its password)"; exit 1; }
	set -- "$@" -v "$(cd "$(dirname "$KEYSTORE")" && pwd)/$(basename "$KEYSTORE")":/key/keystore.p12:ro \
		-v "$(cd "$(dirname "$KS_PASS")" && pwd)/$(basename "$KS_PASS")":/key/pass:ro
fi
podman run --rm --pull=missing "$@" -e IMAGE_REF="$IMAGE" -e DEBIAN_SNAPSHOT="$DEBIAN_SNAPSHOT" \
	-e VERSION_CODE="${VERSION_CODE:-1}" -e VERSION_NAME="${VERSION_NAME:-0.0.0-dev}" -e USER_SLOT="$USER_SLOT" \
	-e KEYKIND="$KEYKIND" -e APK_PACKAGE="$APK_PACKAGE" -e APK_LABEL="$APK_LABEL" -v "$HERE":/recipe:ro -v "$OUT":/out "$IMAGE" sh /recipe/in-container.sh

if [ "$KEYKIND" = release ]; then
	got=$(tr 'A-F' 'a-f' < "$OUT/signer-cert.sha256" | tr -d ' :\n')
	want=$(echo "$RELEASE_SIGNER" | tr 'A-F' 'a-f' | tr -d ' :')
	[ "$got" = "$want" ] || { rm -f "$OUT/open-quest-vr.apk"; echo "build.sh: signed by $got, not RELEASE_SIGNER"; exit 1; }
fi
set --
if [ -n "${BOOT:-}" ]; then
	for f in $(cd "$STAGE" && find . -type f | sed 's|^\./||' | LC_ALL=C sort); do
		set -- "$@" --expect "assets/oqvr/boot/$f=$STAGE/$f"
	done
fi
python3 -I "$HERE/check_apk.py" "$OUT/open-quest-vr.apk" --package "$APK_PACKAGE" ${APK_LABEL:+--label "$APK_LABEL"} \
	--signer "$(cat "$OUT/signer-cert.sha256")" --version-code "${VERSION_CODE:-1}" \
	--version-name "${VERSION_NAME:-0.0.0-dev}" ${ROOTFS:+--expect assets/qkx/rootfs.sqfs="$ROOTFS"} \
	--expect assets/oqvr/bin/launch.sh="$BIN/launch.sh" --expect assets/oqvr/bin/after.sh="$BIN/after.sh" \
	--expect assets/oqvr/bin/collect.sh="$BIN/collect.sh" --expect assets/oqvr/bin/userfiles.sh="$BIN/userfiles.sh" \
	--expect assets/oqvr/bin/wifinets.sh="$BIN/wifinets.sh" --expect assets/oqvr/bin/store.sh="$BIN/store.sh" \
	--expect assets/oqvr/bin/oqvr-volume.bin="$OUT/oqvr-volume.bin" \
	${FIRMWARE:+--expect assets/oqvr/firmware.txt="$FIRMWARE"} "$@" \
	--entries "$OUT/entries.json" --manifest "$OUT/handoff-manifest.json"
python3 -I "$HERE/handoff_fit.py" "$OUT/handoff-manifest.json"
(cd "$OUT" && sha256sum open-quest-vr.apk > open-quest-vr.apk.sha256 && cat open-quest-vr.apk.sha256)
ls -l "$OUT/open-quest-vr.apk" | awk '{print "build.sh: " $5 " bytes"}'
