# SPDX-License-Identifier: GPL-3.0-or-later
SUMMARY = "The release set: every artifact the kexec path and the app take, and one manifest of their sha256"
DESCRIPTION = "Collects the deployed kernel Image, DTB, modules tarball, initramfs, loader map, root image and \
bundles into an immutable directory named after the manifest's own digest, and writes manifest.json."
LICENSE = "GPL-3.0-or-later"
INHIBIT_DEFAULT_DEPS = "1"
PACKAGES = ""
inherit nopackages deploy

# role:recipe:task:file. The task is what the release waits for, the file is its name under DEPLOY_DIR_IMAGE.
# Roles: kernel, dtb, modules, loader (the boot path) and initramfs, rootfs, bundle (a tarball), tool (one static
# binary or script, as today's pins name them).
OQVR_ARTIFACTS = " \
    rootfs:oqvr-image:do_image_complete:oqvr-image-quest2.rootfs.squashfs \
    bundle:oqvr-ssh:do_deploy:oqvr-ssh/oqvr-ssh.tar.xz \
    bundle:oqvr-turnip:do_deploy:oqvr-turnip/turnip.tar.xz \
    tool:oqvr-cam:do_deploy:oqvr-cam/oqvr-cam \
    tool:oqvr-ctrllink:do_deploy:oqvr-ctrllink/oqvr-ctrllink \
    tool:oqvr-vdec:do_deploy:oqvr-vdec/oqvr-vdec \
    tool:oqvr-lobby:do_deploy:oqvr-lobby/lobby \
"
# Added as their recipes land: kernel, dtb and modules (linux-oqvr:do_deploy), initramfs (oqvr-initramfs),
# loader (oqvr-loader) and the other userspace bundles.

python () {
    deps = []
    for ent in d.getVar('OQVR_ARTIFACTS').split():
        role, recipe, task, name = ent.split(':', 3)
        deps.append('%s:%s' % (recipe, task))
    d.appendVarFlag('do_deploy', 'depends', ' ' + ' '.join(sorted(set(deps))))
}

python do_deploy() {
    import hashlib, json, os, shutil
    dep = d.getVar('DEPLOY_DIR_IMAGE')
    def sha(p):
        h = hashlib.sha256()
        with open(p, 'rb') as f:
            for b in iter(lambda: f.read(1 << 20), b''):
                h.update(b)
        return h.hexdigest()
    arts = []
    for ent in d.getVar('OQVR_ARTIFACTS').split():
        role, recipe, task, name = ent.split(':', 3)
        src = os.path.realpath(os.path.join(dep, name))
        arts.append({'role': role, 'recipe': recipe, 'name': name, 'sha256': sha(src),
                     'size': os.path.getsize(src), 'src': src})
    # Extra layers (build.sh LAYERS): their commits as the host saw them, path=commit:dirty,...
    revs = dict(e.split('=', 1) for e in (d.getVar('OQVR_LAYER_REVS') or '').split(',') if e)
    layers = {}
    for path in d.getVar('BBLAYERS').split():
        if path in revs:
            rev, dirty = revs[path].split(':')
            layers[os.path.basename(path)] = {'commit': rev, 'dirty': dirty == '1'}
            continue
        try:
            import subprocess
            rev = subprocess.check_output(['git', '-C', path, 'rev-parse', 'HEAD'], text=True).strip()
            dirty = subprocess.call(['git', '-C', path, 'diff', '--quiet', 'HEAD']) != 0
        except Exception:
            rev, dirty = 'unknown', True
        layers[os.path.basename(path)] = {'commit': rev, 'dirty': dirty}
    body = {'format': 'oqvr-release-manifest/1', 'distro': d.getVar('DISTRO_VERSION'),
            'machine': d.getVar('MACHINE'), 'source_date_epoch': d.getVar('SOURCE_DATE_EPOCH_FALLBACK'),
            'layers': layers,
            'artifacts': [{k: a[k] for k in ('role', 'recipe', 'name', 'sha256', 'size')} for a in arts]}
    text = json.dumps(body, indent=1, sort_keys=True) + '\n'
    mid = hashlib.sha256(text.encode()).hexdigest()
    # Immutable output: a pinned path never changes content; a new build is a new directory.
    out = os.path.join(d.getVar('DEPLOYDIR'), 'oqvr-release', mid[:16])
    os.makedirs(out, exist_ok=True)
    for a in arts:
        shutil.copyfile(a['src'], os.path.join(out, os.path.basename(a['name'])))
    with open(os.path.join(out, 'manifest.json'), 'w') as f:
        f.write(text)
    with open(os.path.join(d.getVar('DEPLOYDIR'), 'oqvr-release', 'latest'), 'w') as f:
        f.write(mid[:16] + '\n')
}
addtask deploy after do_compile before do_build
do_deploy[nostamp] = "1"
