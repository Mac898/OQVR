#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Two harmless packages that try out the installer of packages (rootfs/apps) on a headset. Host only.

    python3 -I tools/test-packages.py OUTDIR     writes the .ipk files there, prints `SHA256  FILE` for each

  apptest      a text file and a program: a script that prints who it runs as and what it sees, then sleeps for an hour,
               with a .desktop file and an icon, so that WayVR lists it as "Test program". To be installed, started and
               removed.
  setuidtest   a text file and a script with the setuid bit, which does nothing. To be refused, with its path and mode.

Neither has an install script or a dependency, and neither opens a device. The same source gives the same bytes.
"""
import gzip
import hashlib
import io
import os
import sys
import tarfile

VERSION = "1.0"
APPTEST = """#!/bin/sh
echo "apptest: started as $(id -un)"
cat /opt/oqvr/pkg/apptest/hello.txt
grep "^nameserver" /etc/resolv.conf || echo "apptest: no name server"
for p in /dev/kmsg /tmp/oqvr; do
	if [ -e "$p" ]; then echo "apptest: sees $p"; else echo "apptest: no $p"; fi
done
exec sleep 3600
"""
DESKTOP = """[Desktop Entry]
Type=Application
Name=Test program
Comment=Prints who it runs as, then sleeps
Exec=/opt/oqvr/pkg/apptest/apptest
Icon=/opt/oqvr/pkg/apptest/icon.svg
Categories=Utility;
"""
UNIT = """[Unit]
Description=Test program

[Service]
ExecStart=/opt/oqvr/pkg/apptest/apptest
StateDirectory=oqvr-app-apptest
"""
ICON = """<svg xmlns="http://www.w3.org/2000/svg" width="128" height="128" viewBox="0 0 128 128">
<rect width="128" height="128" rx="24" fill="#205090"/><circle cx="64" cy="64" r="34" fill="#ffffff"/></svg>
"""
# name: (description, {path: (mode, contents)})
PACKAGES = {
    "apptest": ("Test application: prints who it runs as, then sleeps", {
        "opt/oqvr/pkg/apptest/apptest": (0o755, APPTEST),
        "opt/oqvr/pkg/apptest/hello.txt": (0o644, "apptest: its text file is there\n"),
        "opt/oqvr/pkg/apptest/icon.svg": (0o644, ICON),
        "opt/oqvr/share/applications/oqvr-app-apptest.desktop": (0o644, DESKTOP),
        "opt/oqvr/lib/systemd/system/oqvr-app-apptest.service": (0o644, UNIT)}),
    "setuidtest": ("Test package that must be refused: a setuid file", {
        "opt/oqvr/pkg/setuidtest/setuidtest": (0o4755, "#!/bin/sh\nexit 0\n"),
        "opt/oqvr/pkg/setuidtest/hello.txt": (0o644, "setuidtest: this package should not be installed\n")}),
}


def tar_gz(files):
    """{path: (mode, contents)} as a gzipped tar file, everything root's, without a time in it."""
    raw = io.BytesIO()
    with tarfile.open(fileobj=raw, mode="w", format=tarfile.GNU_FORMAT) as t:
        for path, (mode, text) in sorted(files.items()):
            m = tarfile.TarInfo("./" + path)
            m.mode, m.size, m.uname, m.gname = mode, len(text.encode()), "root", "root"
            t.addfile(m, io.BytesIO(text.encode()))
    return gzip.compress(raw.getvalue(), mtime=0)


def ipk(name, description, files):
    """The package as opkg-build lays it out: debian-binary, control and data in an ar file."""
    control = (f"Package: {name}\nVersion: {VERSION}\nArchitecture: all\nMaintainer: OQVR\n"
               f"Description: {description}\n")
    out = b"!<arch>\n"
    for member, data in (("debian-binary", b"2.0\n"), ("control.tar.gz", tar_gz({"control": (0o644, control)})),
                         ("data.tar.gz", tar_gz(files))):
        out += f"{member:<16}{0:<12}{0:<6}{0:<6}{'100644':<8}{len(data):<10}`\n".encode() + data + b"\n" * (len(data) % 2)
    return out


def main(argv):
    if len(argv) != 1 or argv[0].startswith("-"):
        print(__doc__, file=sys.stderr)
        return 2
    os.makedirs(argv[0], exist_ok=True)
    for name, (description, files) in PACKAGES.items():
        data, path = ipk(name, description, files), os.path.join(argv[0], f"{name}_{VERSION}_all.ipk")
        with open(path, "wb") as f:
            f.write(data)
        print(f"{hashlib.sha256(data).hexdigest()}  {path}")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
