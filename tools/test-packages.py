#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Two harmless packages that try out the installer of the applications' root (rootfs/apps) on a headset. Host only.

    python3 -I tools/test-packages.py OUTDIR     writes the .ipk files there, prints `SHA256  FILE` for each

  apptest      a text file and an application of the ordinary profile: a script that prints who it runs as and what it
               sees, then sleeps for an hour, with a .desktop file and an icon, so that WayVR lists it as "Test program".
               To be installed, started, and rolled back or removed.
  setuidtest   a text file and a script with the setuid bit, which does nothing. To be refused, with its path and the
               rule `setuid`.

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
cat /usr/share/apptest/hello.txt
for p in /dev/kmsg /tmp/oqvr; do
	if [ -e "$p" ]; then echo "apptest: sees $p"; else echo "apptest: no $p"; fi
done
exec sleep 3600
"""
DESKTOP = """[Desktop Entry]
Type=Application
Name=Test program
Comment=Prints who it runs as, then sleeps
Exec=/usr/bin/apptest
Icon=apptest
Categories=Utility;
"""
ICON = """<svg xmlns="http://www.w3.org/2000/svg" width="128" height="128" viewBox="0 0 128 128">
<rect width="128" height="128" rx="24" fill="#205090"/><circle cx="64" cy="64" r="34" fill="#ffffff"/></svg>
"""
# name: (description, {path: (mode, contents)})
PACKAGES = {
    "apptest": ("Test application: prints who it runs as, then sleeps", {
        "usr/bin/apptest": (0o755, APPTEST),
        "usr/share/apptest/hello.txt": (0o644, "apptest: its text file is there\n"),
        "usr/share/applications/apptest.desktop": (0o644, DESKTOP),
        "usr/share/icons/hicolor/scalable/apps/apptest.svg": (0o644, ICON),
        "usr/share/oqvr-apps/apps/apptest": (0o644, "exec=/usr/bin/apptest\nprofile=app\n")}),
    "setuidtest": ("Test package that must be refused: a setuid file", {
        "usr/bin/setuidtest": (0o4755, "#!/bin/sh\nexit 0\n"),
        "usr/share/setuidtest/hello.txt": (0o644, "setuidtest: this package should not be installed\n")}),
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
    control = (f"Package: {name}\nVersion: {VERSION}\nArchitecture: all\nMaintainer: Open Quest VR\n"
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
