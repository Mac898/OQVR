# loader: the kexec loader the app boots Linux with

`quest_kexec.ko` is a kernel module for the stock Quest 2 Android kernel. Loaded as root, it stages the Linux
kernel, initramfs and device tree, checks that it fits the running kernel, and jumps to Linux without unlocking the
bootloader. The app (see [apk/](../apk/README.md)) carries one build of it per Android kernel group, picked by
`uname -r` and confirmed on the headset by a self-check before anything changes.

This folder comes from **quest-kexec** ([YusufOzmen01/quest-kexec](https://github.com/YusufOzmen01/quest-kexec),
itself based on [kexec-at-home](https://github.com/provide-salad/kexec-at-home)), through the Quest 2 fork
[Mac898/quest-kexec](https://github.com/Mac898/quest-kexec) (branch `mainline-support`), which adds the Quest 2
board, the userspace-from-APK handoff, the kernel compatibility self-check and the two helper modules. Only what this
project builds or runs is here. The fork keeps the rest (its own APK, initramfs, boards, ROM tools). Licence:
GPL-2.0 ([LICENSE](LICENSE)), as upstream. How the loader stages and enters the kernel, and what the kernel expects,
is in [docs/booting.md](../docs/booting.md).

| Path | What |
|---|---|
| `module/` | the loader (`loader.c`, `transition.S`, `handoff.c`, `selfcheck.c`, headers), its helpers `ion_secmap.c` (prints the secure ION ranges before the jump, then refuses to stay loaded) and `marker_read.c` (reads the retained kexec log), the kbuild `Makefile`, and `tests/btf/` (host test of the self-check's BTF reader) |
| `groups.json` | the Android kernel groups: per group the published kernel source commit it builds against, its CRC set, the releases it covers and was checked against, its helpers |
| `kernel-exports.txt` | the kernel objects that export what the modules import |
| `build.sh`, `groups.py` | the build of every group and the loader map |
| `reviewed.sha256` | loader and helper builds that passed the project's safety review |
| `tools/prepare.py`, `tools/handoff-dtb.sh` | the boot files' layout and the handoff's DTB reservations, used by `apk/boot.py` |

## Kernel groups

Meta publishes the source of every Quest 2 Android kernel build in
[oculus-linux-kernel](https://github.com/facebookincubator/oculus-linux-kernel) (branch
`oculus-quest2-kernel-master`). Builds whose exported symbols have the same CRCs form a group: one loader binary
loads on all of them, and the kernel refuses it (before any of its code runs) on a build of another group. Within a
group the published builds give byte-identical loaders in every loaded section, so each group is built once, at the
`build_commit` in `groups.json`.

The self-check (`module/selfcheck.c`) verifies what the CRCs do not cover (the names the loader resolves, private
structure layouts and prototypes from the kernel's BTF). Anything it cannot verify is accepted only on a kernel whose
release is in the group's `known_releases`: the releases whose published source was checked to give exactly this
module's code. The build writes that list into each group's `qkx_releases.h`; the default header in `module/` lists
none, so a hand-made build refuses unverified items everywhere. A kernel the map does not list is warned about by the
app and probed with the self-check, never silently accepted.

## Building

```sh
loader/build.sh --out DIR [--work DIR] [--kernel-git DIR] [--reference DIR] [--reviewed FILE] [--jobs N] [GROUP ...]
```

| Option | Default |
|---|---|
| `--out DIR` | required; refused if it exists |
| `--work DIR` | `DIR.work` beside `--out`: the kernel worktree and one build tree per group, about 2 GB, reused |
| `--kernel-git DIR` | `WORK/kernel.git`: a bare repository used as the kernel source cache, made if missing |
| `--reference DIR` | none; an existing clone of the kernel source to borrow objects from, which saves the download |
| `--reviewed FILE` | `loader/reviewed.sha256` |
| `--jobs N` | 6 |
| `GROUP ...` | every group, in `groups.json` order |

Needs git, make, clang, ld.lld, llvm-nm, an `aarch64-linux-gnu-` binutils, flex, bison, bc, python3 and modinfo
(kmod), and network access to the kernel source unless the cache already holds every `build_commit`. No root.

Each group is built one at a time: Meta's config (`oculus_kona_defconfig` merged with `oculus_hollywood_defconfig`),
`make prepare`, the objects in `kernel-exports.txt` and `modules_prepare`, then the three modules against exactly
those CRCs. The build stops if a group's CRC set, `module_layout` CRC or vermagic differs from `groups.json`, if a
module imports a symbol with no CRC, or on a build warning. Output:

```
DIR/loaders.json                        the map: per group release prefix, uname regex, sha256s, review state
DIR/<group>/quest_kexec.ko              the loader
DIR/<group>/{ion_secmap,marker_read}.ko the helpers
DIR/<group>/{crcs.txt,config,build.log}
DIR/SHA256SUMS, BUILD-INFO.txt          sha256s; source revision, kernel commits, toolchain
```

The app build takes the directory as `LOADER_BUILD_MAP` (see [docs/building.md](../docs/building.md)). A group is
"reviewed" in the map only when its binaries' sha256s are in `reviewed.sha256`, otherwise "pending", and the app
build then needs `ALLOW_UNREVIEWED=1` (development builds). Debug paths are mapped to `/loader-build`, so the same
toolchain gives the same files wherever it runs.

Tests: `make -C loader/module/tests/btf` (needs `/sys/kernel/btf/vmlinux` and bpftool on the host).

## Adding a kernel group

When Meta publishes a new build, build it and compare its `crcs.txt`. If its CRCs match a group, add it to that
group's `published_builds`. Otherwise add a new group with its `build_commit`, `crcset`, `module_layout_crc` and
`known_releases`. A new group's loader is a new binary that runs on the headset: compare its code with an existing
group's before it reaches one.
