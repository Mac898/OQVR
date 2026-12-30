# SPDX-License-Identifier: GPL-3.0-or-later
SUMMARY = "The release: an empty package that needs at least the versions of the programs it was made with"
DESCRIPTION = "Its version is the release's number. At least, never exactly: one program can be brought up to date alone."
LICENSE = "GPL-3.0-or-later"
LIC_FILES_CHKSUM = "file://${COMMON_LICENSE_DIR}/GPL-3.0-or-later;md5=1c76c4cc354acaac30ed4d5eefea7245"

# "~": opkg sorts 0.7.0~pre2 before 0.7.0, and 0.7.0-pre2 after it.
PV = "${@d.getVar('OQVR_RELEASE_VERSION').replace('-', '~')}"
INHIBIT_DEFAULT_DEPS = "1"
S = "${UNPACKDIR}"
# Not allarch: its dependencies' versions are those of this machine's packages.
inherit oqvr-program-list

do_configure[noexec] = "1"
do_compile[noexec] = "1"
do_install[noexec] = "1"

PACKAGES = "${PN}"
ALLOW_EMPTY:${PN} = "1"
do_package[depends] += "${@oqvr_program_depends(d, 'do_packagedata')}"
python oqvr_programs_at_least() {
    d.setVar('RDEPENDS:' + d.getVar('PN'), ' '.join('%s (>= %s)' % (n, oqvr_program_version(d, n)) for _, n in oqvr_programs(d)))
}
PACKAGESPLITFUNCS =+ "oqvr_programs_at_least"
