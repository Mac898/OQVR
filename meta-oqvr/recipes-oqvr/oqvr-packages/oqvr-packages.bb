# SPDX-License-Identifier: GPL-3.0-or-later
SUMMARY = "The programs' packages with their index, and the package list of the release"
DESCRIPTION = "oqvr-packages.tar: the packages the root image carries for its programs (oqvr-shipped), as .ipk files with opkg's index \
(Packages); base-status, the root image's own packages as opkg on the headset knows them: what a program may depend on that \
no feed has; and the changelogs of our recipes (changelogs/RECIPE.changelog). tools/publish-packages.py \
makes a feed of it. packages.json: what the root image and the programs were made from, one entry per package (name, version, \
architecture, recipe, licence, installed size), with the .ipk file's sha256 and size for the programs."
LICENSE = "GPL-3.0-or-later"
INHIBIT_DEFAULT_DEPS = "1"
PACKAGES = ""
inherit nopackages deploy oqvr-program-list

OQVR_PACKAGES_BASE = "oqvr-image"

# A recipe's changelog lies beside it, RECIPE.changelog, in Debian's format; its newest entry is for the package's whole
# version, such as 1.0+oqvr1-r0.
OQVR_CHANGELOGS = "${@' '.join(l + '/recipes-*/*/*.changelog' for l in d.getVar('BBLAYERS').split())}"
do_compile[file-checksums] += "${@' '.join(g + ':True' for g in d.getVar('OQVR_CHANGELOGS').split())}"

do_compile[cleandirs] = "${B}"
do_compile[depends] += "${OQVR_PACKAGES_BASE}:do_image_complete oqvr-shipped:do_deploy"
python do_compile() {
    import glob, hashlib, json, os, shutil, subprocess
    import oe.packagedata

    def entry(name, arch, ver):
        info = oe.packagedata.read_pkgdatafile(d.expand('${PKGDATA_DIR}/runtime-reverse/') + name)
        size = [v for k, v in info.items() if k.startswith('PKGSIZE:')]
        if not info or len(size) != 1:
            bb.fatal('no package data for %s' % name)
        lic = [v for k, v in info.items() if k.startswith('LICENSE:')] or [info['LICENSE']]
        return {'name': name, 'version': ver, 'arch': arch, 'recipe': info['PN'], 'license': lic[0],
                'installed_size': int(size[0])}

    base = []
    # The image's packages, from the list its build wrote: name, architecture, version per line.
    with open(d.expand('${DEPLOY_DIR_IMAGE}/${OQVR_PACKAGES_BASE}-${MACHINE}.rootfs.manifest')) as f:
        for line in f:
            base.append(entry(*line.split()))
    if not base:
        bb.fatal('no packages in the root image')
    b = d.getVar('B')
    subprocess.run(['tar', '-xf', d.expand('${DEPLOY_DIR_IMAGE}/oqvr-packages/oqvr-shipped.tar'), '-C', b], check=True)
    feed = os.path.join(b, 'oqvr-packages')
    os.rename(os.path.join(b, 'shipped', 'ipk'), feed)
    shutil.copyfile(d.expand('${DEPLOY_DIR_IMAGE}/${OQVR_PACKAGES_BASE}-${MACHINE}.base-status'), os.path.join(feed, 'base-status'))
    os.makedirs(os.path.join(feed, 'changelogs'))
    for g in d.getVar('OQVR_CHANGELOGS').split():
        for src in glob.glob(g):
            shutil.copyfile(src, os.path.join(feed, 'changelogs', os.path.basename(src)))
    programs = []
    for fn in sorted(os.listdir(feed)):
        if not fn.endswith('.ipk'):
            continue
        name, ver, arch = fn[:-4].split('_')
        p = entry(name, arch, ver)
        p['file'] = fn
        with open(os.path.join(feed, fn), 'rb') as f:
            p['sha256'] = hashlib.file_digest(f, 'sha256').hexdigest()
        p['size'] = os.path.getsize(os.path.join(feed, fn))
        programs.append(p)
    with open(os.path.join(b, 'packages.json'), 'w') as f:
        json.dump({'format': 'oqvr-package-list/1', 'images': {d.getVar('OQVR_PACKAGES_BASE'): base}, 'programs': programs},
                  f, indent=1, sort_keys=True)
        f.write('\n')
}

do_deploy() {
	install -d ${DEPLOYDIR}/oqvr-packages
	tar --sort=name --mtime="@${SOURCE_DATE_EPOCH}" --owner=0 --group=0 --numeric-owner --mode=u=rwX,go=rX \
		-C ${B} -cf ${DEPLOYDIR}/oqvr-packages/oqvr-packages.tar oqvr-packages
	install -m 0644 ${B}/packages.json ${DEPLOYDIR}/oqvr-packages/packages.json
}
addtask deploy after do_compile before do_build
