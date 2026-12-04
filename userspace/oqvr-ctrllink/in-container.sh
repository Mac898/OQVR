#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Runs inside the pinned Ubuntu container (userspace/oqvr-ctrllink/build.sh): the aarch64 cross toolchain from the
# Ubuntu archive as it stood at UBUNTU_SNAPSHOT (snapshot.ubuntu.com), then the static binary into /out.
#   /src  the sources (read only)    /out  OUT (the binary, TOOLCHAIN.txt)
set -eu
: "${UBUNTU_SNAPSHOT:?}"
export DEBIAN_FRONTEND=noninteractive

if [ -n "${APT_CACHE:-}" ]; then
	mkdir -p "$APT_CACHE/archives/partial"
	echo "Dir::Cache::archives \"$APT_CACHE/archives\";" > /etc/apt/apt.conf.d/90cache
	echo 'Binary::apt::APT::Keep-Downloaded-Packages "true";' > /etc/apt/apt.conf.d/91keep
	rm -f /etc/apt/apt.conf.d/docker-clean
fi
# The snapshot service is https only and the base image has no CA certificates: those come first, from the archive
# as it is today (they only open the connection; apt checks the snapshot's signatures itself).
apt-get -qq update
apt-get -qq install -y --no-install-recommends ca-certificates > /dev/null
src=/etc/apt/sources.list.d/ubuntu.sources
sed -i -e "s|^URIs: http://archive.ubuntu.com/ubuntu/\?\$|URIs: https://snapshot.ubuntu.com/ubuntu/$UBUNTU_SNAPSHOT/|" \
	-e "s|^URIs: http://security.ubuntu.com/ubuntu/\?\$|URIs: https://snapshot.ubuntu.com/ubuntu/$UBUNTU_SNAPSHOT/|" $src
! grep -q '^URIs: http://\(archive\|security\)\.ubuntu\.com' $src || { echo "error: $src not moved to the snapshot" >&2; exit 1; }
grep -q '^URIs: https://snapshot\.ubuntu\.com/' $src || { echo "error: $src has no snapshot URI" >&2; exit 1; }
echo 'Acquire::Check-Valid-Until "false";' > /etc/apt/apt.conf.d/92snapshot
apt-get -qq update
apt-get -qq install -y --no-install-recommends \
	gcc-aarch64-linux-gnu libc6-dev-arm64-cross > /dev/null

{
	echo "image $IMAGE_REF"
	echo "ubuntu snapshot $UBUNTU_SNAPSHOT"
	dpkg-query -W -f '${Package} ${Version}\n' gcc-aarch64-linux-gnu 'gcc-*-aarch64-linux-gnu' \
		'libgcc-*-dev-arm64-cross' binutils-aarch64-linux-gnu libc6-dev-arm64-cross libc6-arm64-cross | sort -u
	aarch64-linux-gnu-gcc --version | head -n 1
} > /out/TOOLCHAIN.txt
cat /out/TOOLCHAIN.txt

# Stripped, no build id, source paths mapped to ".": the binary depends only on the sources and the toolchain.
cd /src
aarch64-linux-gnu-gcc -std=gnu11 -O2 -Wall -Wextra -Werror -Wno-unused-parameter -static -s -Wl,--build-id=none \
	-ffile-prefix-map=/src=. -I/src -o /out/oqvr-ctrllink /src/oqvr-ctrllink.c -lm
echo "built /out/oqvr-ctrllink"
