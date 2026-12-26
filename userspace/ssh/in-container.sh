#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Runs inside an Alpine container: the PC's own dropbearkey and nft (amd64) from the same sources and options as the
# headset's, which meta-oqvr builds. Builds static dropbear + dropbearkey (localoptions.h) and a static nft (libmnl,
# libnftnl, nftables; mini-gmp, no CLI, no JSON, no xtables) from the pinned source tarballs in /src.
#   /src     the tarballs of SOURCES (read-only)    /recipe  this directory (read-only)    /out  output
# Output: /out/<arch>/{dropbear,dropbearkey,nft,BUILD-INFO.txt}
set -eu
arch=$(uname -m)
out=/out/$arch
mkdir -p "$out"
cd /src
grep -v '^#' /recipe/SOURCES | while read -r sha file url; do
	[ -n "$sha" ] || continue
	echo "$sha  $file" | sha256sum -c >/dev/null 2>&1 || { echo "error: $file is not $sha" >&2; exit 1; }
done
apk add -q --no-progress build-base linux-headers pkgconf bison flex >/dev/null
jobs=${BUILD_JOBS:-4}
b=/build
rm -rf "$b"; mkdir -p "$b" /opt/nf
cd "$b"
for f in /src/libmnl-*.tar.bz2 /src/dropbear-*.tar.bz2; do tar -xjf "$f"; done
for f in /src/libnftnl-*.tar.xz /src/nftables-*.tar.xz; do tar -xJf "$f"; done
export CFLAGS="-Os -fstack-protector-strong -D_FORTIFY_SOURCE=2"
export SOURCE_DATE_EPOCH=0          # nftables embeds a build stamp (configure.ac BUILD_STAMP): reproducible builds
export PKG_CONFIG_PATH=/opt/nf/lib/pkgconfig

(cd libmnl-* && ./configure -q --prefix=/opt/nf --enable-static --disable-shared && make -s -j"$jobs" && make -s install)
(cd libnftnl-* && ./configure -q --prefix=/opt/nf --enable-static --disable-shared && make -s -j"$jobs" && make -s install)
(cd nftables-* && ./configure -q --prefix=/opt/nf --enable-static --disable-shared --with-mini-gmp --without-cli \
	--without-json --without-xtables --disable-man-doc --disable-python && make -s -j"$jobs" LDFLAGS=-all-static)
nft=$(ls -d "$b"/nftables-*)/src/nft
[ -x "$nft" ] || nft=$(ls -d "$b"/nftables-*)/src/.libs/nft
cp "$nft" "$out/nft"

cd "$b"/dropbear-*
cp /recipe/localoptions.h localoptions.h
./configure -q --enable-static --disable-zlib --disable-pam --disable-syslog --disable-lastlog \
	--disable-utmp --disable-utmpx --disable-wtmp --disable-wtmpx --disable-loginfunc --disable-pututline \
	--disable-pututxline --enable-bundled-libtom
make -s -j"$jobs" PROGRAMS="dropbear dropbearkey" STATIC=1
cp dropbear dropbearkey "$out/"

strip "$out/dropbear" "$out/dropbearkey" "$out/nft"
for x in dropbear dropbearkey nft; do
	file_out=$(readelf -l "$out/$x" | grep -c INTERP || true)
	[ "$file_out" = 0 ] || { echo "error: $x is not static" >&2; exit 1; }
done
{
	echo "arch $arch"
	echo "image ${IMAGE_REF:-unknown} (alpine $(cat /etc/alpine-release))"
	echo "gcc $(gcc -dumpversion); musl $(apk info -e -v musl-dev 2>/dev/null || echo ?)"
	grep -v '^#' /recipe/SOURCES | awk 'NF {print "source " $2 " " $1}'
	echo "localoptions.h $(sha256sum /recipe/localoptions.h | cut -d' ' -f1)"
	"$out/dropbear" -V 2>&1 | head -n 1 | sed 's/^/version /' || true
	# nft --version opens a netlink socket first, which qemu-user cannot emulate: the version from the tarball name
	echo "version nftables $(ls /src | sed -n 's/^nftables-\(.*\)\.tar\.xz$/\1/p') (source tarball)"
	(cd "$out" && sha256sum dropbear dropbearkey nft)
} > "$out/BUILD-INFO.txt"
cat "$out/BUILD-INFO.txt"
