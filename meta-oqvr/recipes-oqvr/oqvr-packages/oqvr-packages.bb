# SPDX-License-Identifier: GPL-3.0-or-later
SUMMARY = "The application root's packages with their index, and the package lists of the images"
DESCRIPTION = "oqvr-packages.tar: every package installed in oqvr-apps-image, as its ipk file, and opkg's index \
(Packages), and the changelogs of our recipes (changelogs/RECIPE.changelog), from which tools/publish-packages.py \
makes a feed. packages.json: what the root image and the application root were made from, one entry per package (name, \
version, architecture, recipe, licence, installed size), with the ipk file's sha256 and size for those in the tar."
LICENSE = "GPL-3.0-or-later"
INHIBIT_DEFAULT_DEPS = "1"
DEPENDS = "opkg-utils-native"
PACKAGES = ""
inherit nopackages deploy

OQVR_PACKAGES_BASE = "oqvr-image"
OQVR_PACKAGES_APPS = "oqvr-apps-image"

# A recipe's changelog lies beside it, RECIPE.changelog, in Debian's format; its newest entry is for the package's whole
# version, such as 1.0-r0.
OQVR_CHANGELOGS = "${OQVR_TOP}/meta-oqvr/recipes-*/*/*.changelog"
do_compile[file-checksums] += "${OQVR_CHANGELOGS}:True"

do_compile[cleandirs] = "${B}"
do_compile[depends] += "${OQVR_PACKAGES_BASE}:do_image_complete ${OQVR_PACKAGES_APPS}:do_image_complete"
python do_compile() {
    import glob, hashlib, json, os, shutil, subprocess
    import oe.packagedata

    def installed(image):
        """The image's packages, from the list its build wrote: name, architecture, version per line."""
        fn = '%s/%s-%s.rootfs.manifest' % (d.getVar('DEPLOY_DIR_IMAGE'), image, d.getVar('MACHINE'))
        out = []
        with open(fn) as f:
            for line in f:
                name, arch, ver = line.split()
                info = oe.packagedata.read_pkgdatafile(d.expand('${PKGDATA_DIR}/runtime-reverse/') + name)
                size = [v for k, v in info.items() if k.startswith('PKGSIZE:')]
                if not info or len(size) != 1:
                    bb.fatal('%s: no package data for %s' % (image, name))
                lic = [v for k, v in info.items() if k.startswith('LICENSE:')] or [info['LICENSE']]
                out.append({'name': name, 'version': ver, 'arch': arch, 'recipe': info['PN'], 'license': lic[0],
                            'installed_size': int(size[0])})
        if not out:
            bb.fatal('%s: no packages in %s' % (image, fn))
        return out

    base, apps = installed(d.getVar('OQVR_PACKAGES_BASE')), installed(d.getVar('OQVR_PACKAGES_APPS'))
    feed = os.path.join(d.getVar('B'), 'oqvr-packages')
    os.makedirs(feed)
    for p in apps:
        # An epoch ("1:") is not part of the file name.
        p['file'] = '%s_%s_%s.ipk' % (p['name'], p['version'].split(':', 1)[-1], p['arch'])
        src = os.path.join(d.getVar('DEPLOY_DIR_IPK'), p['arch'], p['file'])
        if not os.path.isfile(src):
            bb.fatal('no package file %s' % src)
        shutil.copyfile(src, os.path.join(feed, p['file']))
        with open(src, 'rb') as f:
            p['sha256'] = hashlib.file_digest(f, 'sha256').hexdigest()
        p['size'] = os.path.getsize(src)
    os.makedirs(os.path.join(feed, 'changelogs'))
    for src in glob.glob(d.getVar('OQVR_CHANGELOGS')):
        shutil.copyfile(src, os.path.join(feed, 'changelogs', os.path.basename(src)))
    # Both checksums, as OpenEmbedded's own index: opkg checks SHA-256 where the index has it (conf/distro/oqvr.conf).
    subprocess.run(['opkg-make-index', '--checksum', 'md5', '--checksum', 'sha256', '-p',
                    os.path.join(feed, 'Packages'), feed], check=True, stdout=subprocess.DEVNULL)
    with open(os.path.join(d.getVar('B'), 'packages.json'), 'w') as f:
        json.dump({'format': 'oqvr-package-list/1',
                   'images': {d.getVar('OQVR_PACKAGES_BASE'): base, d.getVar('OQVR_PACKAGES_APPS'): apps}},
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
