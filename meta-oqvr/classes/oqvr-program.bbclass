# SPDX-License-Identifier: GPL-3.0-or-later
# A program of the headset's: a package whose files are all under /opt/oqvr, which on the headset is a folder of its own
# storage (oqvr-packages), not the root image. Its version is upstream's (PV) and our revision OQVR_REV, raised by hand
# for every change that is to reach a headset, with an entry in RECIPE.changelog beside the recipe (Debian's format).
OQVR_REV ?= "1"
PKGV = "${PV}+oqvr${OQVR_REV}"

OQVR_PROGRAMS_DIR = "/opt/oqvr"
# Units a program brings: the root image has a link to this directory among systemd's own (oqvr-system).
OQVR_PROGRAMS_UNITDIR = "${OQVR_PROGRAMS_DIR}/lib/systemd/system"

# The version is what is written above. OpenEmbedded appends the source's revision to every version with a "+", which
# would make it another one with each commit, and never the changelog's.
python package_setup_pkgv() {
    pass
}

# OpenEmbedded gives a package with a library in a lib/ directory an install script that runs ldconfig, for the system's
# library cache. The system is read-only, and these libraries are found by their path: no script.
PACKAGEFUNCS:append = " oqvr_program_no_ldconfig"
python oqvr_program_no_ldconfig() {
    generated = '#!/bin/sh\n' + d.getVar('ldconfig_postinst_fragment')
    for pkg in d.getVar('PACKAGES').split():
        if d.getVar('pkg_postinst:' + pkg) == generated:
            d.delVar('pkg_postinst:' + pkg)
}
