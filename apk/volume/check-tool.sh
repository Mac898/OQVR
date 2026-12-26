#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# check-tool.sh APK: checks that a built APK's volume tool (assets/oqvr/bin/oqvr-volume.bin) is this tree's
# oqvr-volume.c compiled. Before the first volume is created on a headset, run it on the APK that will create it.
#   1. the APK's entries.txt names the tool with the member's own length and sha256 (launch.sh checks the copy it runs
#      against that line);
#   2. the tool is rebuilt from volume/oqvr-volume.c (volume.h, addon.h, logs.h) in the APK's pinned container (apk/build.sh's
#      IMAGE and DEBIAN_SNAPSHOT, unless given) with build-tool.sh, the APK build's own compile line;
#   3. the rebuilt file and the APK's are the same bytes.
# Prints the sha256 of the sources, of the APK's tool and of the rebuilt one, and the cross compiler's package
# versions (to compare with the APK's BUILD-INFO.txt); exits 0 only when all three checks pass. Rootless podman;
# temporary files under TMPDIR, removed at the end.
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
APKDIR=$(dirname "$HERE")
if [ "${1:-}" = --in-container ]; then
	# In the container: the snapshot's cross compiler, then the tool into /out/rebuilt.bin.
	if [ -n "${DEBIAN_SNAPSHOT:-}" ]; then
		printf 'deb http://snapshot.debian.org/archive/debian/%s bullseye main\n' "$DEBIAN_SNAPSHOT" > /etc/apt/sources.list
		printf 'deb http://snapshot.debian.org/archive/debian-security/%s bullseye-security main\n' "$DEBIAN_SNAPSHOT" >> /etc/apt/sources.list
		rm -f /etc/apt/sources.list.d/*
	fi
	export DEBIAN_FRONTEND=noninteractive
	apt-get -o Acquire::Check-Valid-Until=false -qq update > /dev/null
	apt-get -qq install --no-install-recommends gcc-aarch64-linux-gnu libc6-dev-arm64-cross > /dev/null
	dpkg-query -W gcc-aarch64-linux-gnu libc6-dev-arm64-cross | sed 's/^/check-tool: package /'
	sh /recipe/volume/build-tool.sh /out/rebuilt.bin
	exit 0
fi
APK=${1:?usage: check-tool.sh APK}
[ -f "$APK" ] || { echo "check-tool: no APK at $APK"; exit 1; }
IMAGE=${IMAGE:-$(sed -n 's/^IMAGE=\${IMAGE:-\(.*\)}$/\1/p' "$APKDIR/build.sh")}
DEBIAN_SNAPSHOT=${DEBIAN_SNAPSHOT-$(sed -n 's/^DEBIAN_SNAPSHOT=\${DEBIAN_SNAPSHOT-\(.*\)}$/\1/p' "$APKDIR/build.sh")}
[ -n "$IMAGE" ] || { echo "check-tool: no IMAGE in apk/build.sh"; exit 1; }
W=$(mktemp -d)
trap 'rm -rf "$W"' EXIT
python3 -I - "$APK" "$W/apk.bin" <<'EOF'
import hashlib, sys, zipfile
apk, out = sys.argv[1], sys.argv[2]
with zipfile.ZipFile(apk) as z:
    tool = z.read("assets/oqvr/bin/oqvr-volume.bin")
    ent = z.read("assets/oqvr/boot/entries.txt").decode("ascii")
lines = [l.split() for l in ent.splitlines() if l.split()[:2] == ["file", "oqvr/bin/oqvr-volume.bin"]]
sha = hashlib.sha256(tool).hexdigest()
print(f"check-tool: APK tool {len(tool)} bytes sha256 {sha}")
if lines != [["file", "oqvr/bin/oqvr-volume.bin", str(len(tool)), sha]]:
    sys.exit(f"check-tool: FAIL entries.txt names the tool as {lines}, not its length and sha256")
print("check-tool: entries.txt names the tool with its length and sha256")
open(out, "wb").write(tool)
EOF
for f in oqvr-volume.c volume.h addon.h logs.h build-tool.sh; do
	echo "check-tool: source $f sha256 $(sha256sum "$HERE/$f" | cut -d' ' -f1)"
done
podman run --rm --pull=missing -e DEBIAN_SNAPSHOT="$DEBIAN_SNAPSHOT" -v "$APKDIR":/recipe:ro -v "$W":/out "$IMAGE" \
	sh /recipe/volume/check-tool.sh --in-container
got=$(sha256sum "$W/rebuilt.bin" | cut -d' ' -f1)
want=$(sha256sum "$W/apk.bin" | cut -d' ' -f1)
echo "check-tool: rebuilt tool sha256 $got"
if [ "$got" != "$want" ]; then
	echo "check-tool: FAIL the APK's tool is not this source's build"
	exit 1
fi
echo "check-tool: PASS the APK's volume tool is this source's build"
