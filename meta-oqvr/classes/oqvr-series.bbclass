# SPDX-License-Identifier: GPL-3.0-or-later
# Patch series kept beside the layer: OQVR_TOP/DIR/series, one patch a line: its name, or its path from DIR
# (../OTHER/NAME) when it belongs to another series too. A recipe lists its directories,
# then takes each series' names, in order:
#   OQVR_SERIES_DIRS = "DIR ..."
#   inherit oqvr-series
#   OQVR_X_SERIES := "${@oqvr_series(d, 'DIR')}"
# bitbake's parse cache follows only the files it was told of, and an open() in a recipe is not one: without the mark
# below a longer series leaves the recipe with its old patch list. The mark is set in an anonymous function because
# := evaluates in a copy of the datastore, where it would be lost. := puts the names in the task signatures (a
# reordered series rebuilds too); the patches are file:// entries, which the signatures checksum.
#
# do_deploy also deploys oqvr-series/PN.json, what do_patch applied: the directories, the number of patches and the
# sha256 of their list ("SHA256  NAME" a line, in order). The release manifest carries it, so a release says which
# series each artifact was built from, whatever the parse cache believed. A listed directory may have no series file:
# the recipe names its patches itself.
OQVR_SERIES_DIRS ?= ""
OQVR_SERIES_RECORD = "${WORKDIR}/oqvr-series.json"

def oqvr_series_file(d, sub):
    import os
    return os.path.join(d.getVar('OQVR_TOP'), sub, 'series')

def oqvr_series(d, sub):
    if sub not in d.getVar('OQVR_SERIES_DIRS').split():
        bb.fatal('oqvr-series: %s is not in OQVR_SERIES_DIRS' % sub)
    import os
    with open(oqvr_series_file(d, sub)) as f:
        return ' '.join(os.path.basename(p) for p in f.read().split())

python () {
    for sub in d.getVar('OQVR_SERIES_DIRS').split():
        bb.parse.mark_dependency(d, oqvr_series_file(d, sub))
}

python oqvr_series_record() {
    import hashlib, json, os
    import oe.patch
    names, lines = set(), []
    for url in oe.patch.src_patches(d):
        path = bb.fetch.decodeurl(url)[2]
        names.add(os.path.basename(path))
        lines.append('%s  %s\n' % (bb.utils.sha256_file(path), os.path.basename(path)))
    dirs = []
    for sub in d.getVar('OQVR_SERIES_DIRS').split():
        # A series the build leaves out (one of the kernel's two tails) is not recorded, though the other tail may
        # hold some of its patches.
        if not os.path.exists(oqvr_series_file(d, sub)) or names >= set(oqvr_series(d, sub).split()):
            dirs.append(sub)
    with open(d.getVar('OQVR_SERIES_RECORD'), 'w') as f:
        json.dump({'dirs': dirs, 'patches': len(lines),
                   'sha256': hashlib.sha256(''.join(lines).encode()).hexdigest()}, f, sort_keys=True)
        f.write('\n')
}
do_patch[postfuncs] += "oqvr_series_record"

python oqvr_series_deploy() {
    import os, shutil
    out = os.path.join(d.getVar('DEPLOYDIR'), 'oqvr-series')
    os.makedirs(out, exist_ok=True)
    shutil.copyfile(d.getVar('OQVR_SERIES_RECORD'), os.path.join(out, d.getVar('PN') + '.json'))
}
do_deploy[postfuncs] += "oqvr_series_deploy"
