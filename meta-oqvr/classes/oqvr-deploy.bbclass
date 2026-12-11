# SPDX-License-Identifier: GPL-3.0-or-later
# Deploy a recipe's release files the way the bundle builders' output directories hold them today: the files and a
# SHA256SUMS (`sha256sum` format, names sorted) in DEPLOY_DIR_IMAGE/OQVR_DEPLOY_SUBDIR/.
#   OQVR_DEPLOY_FILES   space-separated paths: an absolute path is taken from the packaged (stripped) tree of ${PN},
#                       so the deployed bytes are the ones the image installs; a relative path is taken from ${B}
#                       (a bundle tarball the recipe made). Each file keeps its base name and mode.
inherit deploy

OQVR_DEPLOY_SUBDIR ?= "${PN}"
OQVR_DEPLOY_FILES ?= ""

python do_deploy() {
    import hashlib, os, shutil
    out = os.path.join(d.getVar('DEPLOYDIR'), d.getVar('OQVR_DEPLOY_SUBDIR'))
    os.makedirs(out, exist_ok=True)
    pkg = os.path.join(d.getVar('PKGDEST'), d.getVar('PN'))
    sums = {}
    for path in d.getVar('OQVR_DEPLOY_FILES').split():
        src = pkg + path if path.startswith('/') else os.path.join(d.getVar('B'), path)
        name = os.path.basename(path)
        if name in sums:
            bb.fatal('oqvr-deploy: two files named %s' % name)
        if not os.path.isfile(src):
            bb.fatal('oqvr-deploy: %s not found' % src)
        shutil.copy2(src, os.path.join(out, name))
        h = hashlib.sha256()
        with open(src, 'rb') as f:
            for b in iter(lambda: f.read(1 << 20), b''):
                h.update(b)
        sums[name] = h.hexdigest()
    if not sums:
        bb.fatal('oqvr-deploy: OQVR_DEPLOY_FILES is empty')
    with open(os.path.join(out, 'SHA256SUMS'), 'w') as f:
        f.write(''.join('%s  %s\n' % (sums[n], n) for n in sorted(sums)))
}
do_deploy[vardeps] += "OQVR_DEPLOY_FILES OQVR_DEPLOY_SUBDIR"
# After do_compile too: a file from ${B} that no package ships leaves do_package's output hash unchanged, so hash
# equivalence would otherwise restore the previous deploy.
addtask deploy after do_compile do_package before do_build
