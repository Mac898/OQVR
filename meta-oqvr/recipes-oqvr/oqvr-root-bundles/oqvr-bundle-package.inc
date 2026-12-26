# SPDX-License-Identifier: GPL-3.0-or-later
# A bundle's own recipe packages the bundle's tree under /opt/oqvr, on the image's one glibc (package ${PN}).
#   OQVR_BUNDLE_TAR      the bundle tarball the recipe made in ${B}
#   OQVR_BUNDLE_SHARED   packages (named as their recipes) whose libraries replace the bundle's copies of them
#   OQVR_BUNDLE_OTHERS   files of the tree another package ships, "PACKAGE:PATH" below /opt/oqvr
# The bundle's own copies of the C library, the loader, libstdc++ and libgcc_s become symlinks to the image's, so
# every program runs on the system glibc while the run scripts keep their paths ($B/lib/ld-linux-aarch64.so.1
# --library-path $B/lib ...); a glibc of another release stops the build. A copy of a library of OQVR_BUNDLE_SHARED
# becomes a symlink to that package's file, once their GNU build IDs show they are one build.
OQVR_BUNDLE_SHARED ?= ""
OQVR_BUNDLE_OTHERS ?= ""

# The libraries the image's packages provide (glibc, libstdc++, libgcc).
OQVR_BUNDLE_SYSLIBS = "ld-linux-aarch64.so.1 libc.so.6 libm.so.6 libpthread.so.0 librt.so.1 libdl.so.2 \
    libresolv.so.2 libstdc++.so.6 libgcc_s.so.1"

# Dependencies of the install step alone: the bundle is compiled without them.
python () {
    deps = []
    for r in d.getVar('OQVR_BUNDLE_SHARED').split():
        deps += ['%s:do_packagedata' % r, '%s:do_populate_sysroot' % r]
    d.appendVarFlag('do_install', 'depends', ' ' + ' '.join(sorted(set(deps))))
}

# ${T}/root-shared.txt: "NAME PATH" for each versioned library (file or link) the OQVR_BUNDLE_SHARED packages ship.
python oqvr_bundle_shared_list() {
    import json, re
    import oe.packagedata
    seen = {}
    for pkg in d.getVar('OQVR_BUNDLE_SHARED').split():
        info = oe.packagedata.read_subpkgdata_dict(pkg, d)
        if 'FILES_INFO' not in info:
            bb.fatal('OQVR_BUNDLE_SHARED: no package data for a package %s' % pkg)
        for path in sorted(json.loads(info['FILES_INFO'])):
            name = os.path.basename(path)
            if not re.match(r'lib.*\.so\.[0-9]', name):
                continue
            if seen.get(name, path) != path:
                bb.fatal('OQVR_BUNDLE_SHARED: %s is both %s and %s' % (name, seen[name], path))
            seen[name] = path
    with open(d.expand('${T}/root-shared.txt'), 'w') as f:
        for name in sorted(seen):
            f.write('%s %s\n' % (name, seen[name]))
}
do_install[prefuncs] += "oqvr_bundle_shared_list"

# oqvr_build_id FILE: the GNU build ID of an ELF file (empty without one).
oqvr_build_id() {
	${READELF} -n "$1" 2>/dev/null | sed -n 's/^ *Build ID: *//p'
}

oqvr_bundle_install() {
	o=${D}/opt/oqvr
	r=${D}${datadir}/oqvr-bundles
	install -d $o $r
	xzcat ${B}/${OQVR_BUNDLE_TAR} | tar -x --no-same-owner -C $o
	: > $r/${PN}.libc
	: > $r/${PN}.shared
	want=$(${STRINGS} ${STAGING_BASELIBDIR}/libc.so.6 | grep -m1 '^GNU C Library')
	for l in $(cd $o && find . -path './*/lib/*' -type f | LC_ALL=C sort); do
		n=${l##*/}
		case " ${OQVR_BUNDLE_SYSLIBS} " in *" $n "*) ;; *) continue ;; esac
		if [ $n = libc.so.6 ]; then
			got=$(${STRINGS} $o/$l | grep -m1 '^GNU C Library')
			[ "$got" = "$want" ] || bbfatal "$l: '$got', the image has '$want'"
		fi
		rm "${o:?}"/"${l:?}"
		ln -s ${base_libdir}/$n $o/$l
		echo "${l#./}" >> $r/${PN}.libc
	done
	for l in $(cd $o && find . -path './*/lib/*' -type f | LC_ALL=C sort); do
		n=${l##*/}
		p=$(awk -v n="$n" '$1 == n {print $2}' ${T}/root-shared.txt)
		[ -n "$p" ] || continue
		got=$(oqvr_build_id $o/$l)
		want=$(oqvr_build_id ${RECIPE_SYSROOT}$p)
		[ -n "$got" ] && [ "$got" = "$want" ] || bbfatal "$l: build ID '$got', the image's $p has '$want'"
		rm "${o:?}"/"${l:?}"
		ln -s $p $o/$l
		echo "${l#./}" >> $r/${PN}.shared
	done
	for e in ${OQVR_BUNDLE_OTHERS}; do
		f=${e#*:}
		[ -f $o/$f ] || bbfatal "OQVR_BUNDLE_OTHERS: no $f in the bundle"
		rm "${o:?}"/"${f:?}"
	done
}

# ${PN}-dev (the sysroot's, in no image): which libraries were replaced, for oqvr-root-bundles' list.
PACKAGES = "${PN} ${PN}-dev"
FILES:${PN} = "/opt/oqvr"
FILES:${PN}-dev = "${datadir}/oqvr-bundles"
RDEPENDS:${PN} = "glibc libstdc++ libgcc ${OQVR_BUNDLE_SHARED} ${@' '.join(sorted({e.split(':')[0] for e in d.getVar('OQVR_BUNDLE_OTHERS').split()}))}"
# The bundle is a prebuilt tree with its own libraries, stripped and checked where it was made.
INSANE_SKIP:${PN} += "file-rdeps already-stripped dev-so libdir ldflags textrel build-deps arch"
EXCLUDE_FROM_SHLIBS = "1"
SKIP_FILEDEPS = "1"
INHIBIT_PACKAGE_STRIP = "1"
INHIBIT_PACKAGE_DEBUG_SPLIT = "1"
