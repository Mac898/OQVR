# SPDX-License-Identifier: GPL-3.0-or-later
SUMMARY = "Init split prototype (qemu): the headset's stage 1 with a stand-in trust chain"
DESCRIPTION = "A newc archive: the headset's /init (initramfs/init.sh), oqvr-init-service, oqvr-init-return, \
the libraries they source and the kernel-log patterns, the musl static BusyBox of the mainline initramfs with its \
applet links, the prototype switch (/etc/oqvr/proto: any watchdog device, no USB gadget, a return that powers the VM \
off) and a stand-in oqvr-init-bringup (the root image's sha256 against a pin on the command line)."
LICENSE = "GPL-3.0-or-later & GPL-2.0-only"
LIC_FILES_CHKSUM = "file://${COMMON_LICENSE_DIR}/GPL-3.0-or-later;md5=1c76c4cc354acaac30ed4d5eefea7245 \
                    file://${COMMON_LICENSE_DIR}/GPL-2.0-only;md5=801f80980d171dd6425610833a22dbe6"
FILESEXTRAPATHS:prepend := "${OQVR_TOP}/initramfs:"
SRC_URI = "file://init.sh file://oqvr-init-service file://oqvr-init-return file://lib/service.sh file://lib/return.sh \
    file://klog-patterns file://oqvr-bringup-proto"
S = "${UNPACKDIR}"
inherit deploy nopackages
INHIBIT_DEFAULT_DEPS = "1"
OQVR_MUSL_DEPLOY = "${TOPDIR}/tmp-musl/deploy/images/${MACHINE}/oqvr-initramfs-tools"
do_compile[mcdepends] = "mc::musl:oqvr-initramfs-tools:do_deploy"

python do_compile() {
    import gzip, os
    t = d.getVar('OQVR_MUSL_DEPLOY')
    s = d.getVar('S')
    mtime = int(d.getVar('SOURCE_DATE_EPOCH'))
    ents = []  # (name, mode, data or link target, rdev)
    for dname in ('bin', 'dev', 'dev/pts', 'etc', 'etc/oqvr', 'lib', 'lib/oqvr', 'proc', 'sys', 'config', 'run', 'tmp',
                  'newroot'):
        ents.append((dname, 0o40755, b'', None))
    ents.append(('dev/console', 0o20600, b'', (5, 1)))
    ents.append(('bin/busybox', 0o100755, open(os.path.join(t, 'busybox'), 'rb').read(), None))
    for a in open(os.path.join(t, 'busybox.applets')).read().split():
        if a != 'busybox':
            ents.append(('bin/' + a, 0o120777, b'busybox', None))
    ents.append(('dev/kmsg', 0o20600, b'', (1, 11)))
    ents.append(('dev/null', 0o20666, b'', (1, 3)))
    ents.append(('init', 0o100755, open(os.path.join(s, 'init.sh'), 'rb').read(), None))
    for n in ('oqvr-init-service', 'oqvr-init-return'):
        ents.append(('bin/' + n, 0o100755, open(os.path.join(s, n), 'rb').read(), None))
    for n in ('service.sh', 'return.sh'):
        ents.append(('lib/oqvr/' + n, 0o100644, open(os.path.join(s, 'lib', n), 'rb').read(), None))
    ents.append(('bin/oqvr-init-bringup', 0o100755, open(os.path.join(s, 'oqvr-bringup-proto'), 'rb').read(), None))
    ents.append(('etc/klog-patterns', 0o100644, open(os.path.join(s, 'klog-patterns'), 'rb').read(), None))
    ents.append(('etc/oqvr/proto', 0o100644, b'init split prototype: the return script logs only\n', None))
    out = bytearray()
    def rec(ino, name, mode, data, rdev):
        nm = name.encode() + b'\0'
        maj, mnr = rdev or (0, 0)
        hdr = '070701' + ''.join('%08X' % v for v in (ino, mode, 0, 0, 1, mtime, len(data), 0, 0, maj, mnr,
                                                       len(nm), 0))
        out.extend(hdr.encode() + nm)
        out.extend(b'\0' * (-len(out) % 4))
        out.extend(data)
        out.extend(b'\0' * (-len(out) % 4))
    for i, (n, m, data, rdev) in enumerate(ents, 1):
        rec(i, n, m, data, rdev)
    rec(0, 'TRAILER!!!', 0, b'', None)
    with open(os.path.join(d.getVar('B'), 'proto-init.cpio.gz'), 'wb') as f:
        with gzip.GzipFile(fileobj=f, mode='wb', mtime=mtime, filename='') as g:
            g.write(bytes(out))
}
do_install[noexec] = "1"
do_deploy() {
	install -d ${DEPLOYDIR}/oqvr-proto
	install -m 0644 ${B}/proto-init.cpio.gz ${DEPLOYDIR}/oqvr-proto/
}
addtask deploy after do_compile before do_build
PACKAGES = ""
