# SPDX-License-Identifier: GPL-3.0-or-later
# The programs a release ships, RECIPE:PACKAGE. The root image has their files as packages, not installed (oqvr-shipped).
# The package with the SLAM add-on's tree; a local layer with settings of its own names its recipe.
OQVR_PROGRAMS_SLAM ?= "oqvr-basalt"
OQVR_PROGRAMS = "oqvr-turnip:oqvr-turnip oqvr-wivrn:oqvr-wivrn oqvr-monado:oqvr-monado-service \
    ${OQVR_PROGRAMS_SLAM}:${OQVR_PROGRAMS_SLAM} oqvr-lobby:oqvr-lobby \
    ${@'oqvr-wayvr:oqvr-wayvr' if d.getVar('OQVR_WAYVR') == '1' else ''} \
    ${@'oqvr-monado:oqvr-monado-steamvr oqvr-hellovr:oqvr-hellovr oqvr-steamlink:oqvr-steamlink' if d.getVar('OQVR_STEAMLINK') == '1' else ''}"

def oqvr_programs(d):
    """[(recipe, package)]"""
    return [tuple(e.split(':')) for e in d.getVar('OQVR_PROGRAMS').split()]

def oqvr_program_depends(d, task):
    return ' '.join(sorted({'%s:%s' % (r, task) for r, _ in oqvr_programs(d)}))

def oqvr_program_version(d, name):
    """The version of the package NAME, as its .ipk file and opkg have it."""
    import oe.packagedata
    info = oe.packagedata.read_subpkgdata_dict(name, d)
    if 'PKGV' not in info:
        bb.fatal('no package data for %s' % name)
    return '%s-%s' % (info['PKGV'], info['PKGR'])

def oqvr_program_file(d, name):
    """The .ipk file of the package NAME."""
    fn = '%s_%s_' % (name, oqvr_program_version(d, name))
    found = [p for a in d.getVar('PACKAGE_ARCHS').split()
             for p in [os.path.join(d.getVar('DEPLOY_DIR_IPK'), a, fn + a + '.ipk')] if os.path.isfile(p)]
    if len(found) != 1:
        bb.fatal('%s: %d package files %s*.ipk' % (name, len(found), fn))
    return found[0]
