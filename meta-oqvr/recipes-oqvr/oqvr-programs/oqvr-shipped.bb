# SPDX-License-Identifier: GPL-3.0-or-later
SUMMARY = "The packages of the release's programs as the root image carries them: a package source for opkg"
DESCRIPTION = "oqvr-shipped.tar: ipk/ (the .ipk files and opkg's index of them), names and versions (NAME, and NAME VERSION, one \
per line), series (0.7 of 0.7.1: the programs' folder on the headset) and id, which names these very files. Every file of a \
program is under /opt/oqvr, and none has an install script."
LICENSE = "GPL-3.0-or-later"
INHIBIT_DEFAULT_DEPS = "1"
DEPENDS = "opkg-utils-native zstd-native"
PACKAGES = ""
inherit nopackages deploy oqvr-program-list

do_compile[cleandirs] = "${B}"
do_compile[depends] += "${@oqvr_program_depends(d, 'do_package_write_ipk')} oqvr-programs:do_package_write_ipk"
do_compile[depends] += "${@oqvr_program_depends(d, 'do_packagedata')} oqvr-programs:do_packagedata"
python do_compile() {
    import hashlib, os, re, shutil, subprocess
    out = os.path.join(d.getVar('B'), 'shipped')
    os.makedirs(os.path.join(out, 'ipk'))

    def members(fn, part):
        ends = {'gz': ['gzip', '-dc'], 'zst': ['zstd', '-dc'], 'xz': ['xz', '-dc']}
        names = subprocess.run(['ar', 't', fn], check=True, capture_output=True, text=True).stdout.split()
        name = [n for n in names if n.startswith(part + '.tar.')][0]
        raw = subprocess.run(['ar', 'p', fn, name], check=True, capture_output=True).stdout
        tar = subprocess.run(ends[name.rsplit('.', 1)[1]], input=raw, check=True, capture_output=True).stdout
        return [n[1:] if n.startswith('./') else '/' + n
                for n in subprocess.run(['tar', '-t'], input=tar, check=True, capture_output=True).stdout.decode().splitlines()]

    names = [n for _, n in oqvr_programs(d)] + ['oqvr-programs']
    vers, sums, bad = [], [], []
    for n in names:
        src = oqvr_program_file(d, n)
        outside = [p for p in members(src, 'data') if not (p + '/').startswith('/opt/oqvr/') and p not in ('/', '/opt/')]
        if outside:
            bad.append('%s: files outside /opt/oqvr, where opkg cannot write on the headset: %s' % (n, ' '.join(outside[:8])))
        scripts = [p for p in members(src, 'control') if re.fullmatch('/(pre|post)(inst|rm)', p)]
        if scripts:
            bad.append('%s: install scripts: %s' % (n, ' '.join(scripts)))
        shutil.copyfile(src, os.path.join(out, 'ipk', os.path.basename(src)))
        with open(src, 'rb') as f:
            sums.append('%s %s' % (hashlib.file_digest(f, 'sha256').hexdigest(), os.path.basename(src)))
        vers.append('%s %s' % (n, oqvr_program_version(d, n)))
    if bad:
        bb.fatal('\n'.join(bad))
    # Both checksums, as OpenEmbedded's own index: opkg checks SHA-256 where it was built to.
    subprocess.run(['opkg-make-index', '--checksum', 'md5', '--checksum', 'sha256', '-p',
                    os.path.join(out, 'ipk', 'Packages'), os.path.join(out, 'ipk')], check=True, stdout=subprocess.DEVNULL)

    def put(name, text):
        with open(os.path.join(out, name), 'w') as f:
            f.write(text)
    put('names', ''.join(n + '\n' for n in names))
    put('versions', ''.join(v + '\n' for v in vers))
    put('series', '.'.join(d.getVar('OQVR_RELEASE_VERSION').split('.')[:2]) + '\n')
    put('id', hashlib.sha256('\n'.join(sorted(sums)).encode()).hexdigest()[:16] + '\n')
}

do_deploy() {
	install -d ${DEPLOYDIR}/oqvr-packages
	tar --sort=name --mtime="@${SOURCE_DATE_EPOCH}" --owner=0 --group=0 --numeric-owner --mode=u=rwX,go=rX \
		-C ${B} -cf ${DEPLOYDIR}/oqvr-packages/oqvr-shipped.tar shipped
}
addtask deploy after do_compile before do_build
