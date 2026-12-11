# SPDX-License-Identifier: GPL-3.0-or-later
# Helpers for the bundle tarballs the headset unpacks with BusyBox (`xzcat | tar -x`), made as the bundle builders
# under userspace/ make them: every file listed in SHA256SUMS, a reproducible tarball.

# oqvr_bundle_sums PARENT NAME: write PARENT/NAME/SHA256SUMS listing every file under NAME as NAME/..., sorted,
# except SHA256SUMS and BUILD-INFO.txt (the files the headset checks before a run).
oqvr_bundle_sums() {
	(cd "$1" && find "$2" -type f ! -path "$2/SHA256SUMS" ! -path "$2/BUILD-INFO.txt" | LC_ALL=C sort |
		xargs sha256sum) > "$1/$2/SHA256SUMS"
}

# oqvr_bundle_tar PARENT NAME OUT: OUT = NAME/ of PARENT as tar.xz: sorted names, owner 0:0, every mtime
# SOURCE_DATE_EPOCH, xz with a CRC32 check (BusyBox's unxz reads it).
oqvr_bundle_tar() {
	find "$1/$2" -exec touch -h -d "@${SOURCE_DATE_EPOCH}" {} +
	tar --sort=name --mtime="@${SOURCE_DATE_EPOCH}" --owner=0 --group=0 --numeric-owner -C "$1" -cf - "$2" |
		xz -6 --check=crc32 -T1 > "$3"
}

# oqvr_bundle_needed DIR: fail if an ELF file under DIR needs a library that is not in DIR/lib.
oqvr_bundle_needed() {
	miss=0
	for f in $(find "$1" -type f); do
		head -c 4 "$f" | grep -q 'ELF' || continue
		for n in $(${READELF} -d "$f" | sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p'); do
			[ -f "$1/lib/$n" ] || { bberror "$f needs $n, not in $1/lib"; miss=1; }
		done
	done
	[ $miss = 0 ] || bbfatal "bundle $1 is missing libraries"
}
