# loader

`quest_kexec.ko` is a kernel module for the headset's Android kernel. Loaded as root, it checks that it fits the running
system, loads the Linux kernel, initramfs and device tree, and jumps into Linux without unlocking the bootloader. What
Linux expects of that jump is in [docs/booting.md](../docs/booting.md). The app uses it at each launch; to start a kernel from
a PC, see [kexec/](../kexec/README.md).

It comes from **quest-kexec** ([YusufOzmen01/quest-kexec](https://github.com/YusufOzmen01/quest-kexec), itself based on
[kexec-at-home](https://github.com/provide-salad/kexec-at-home)) through the Quest 2 fork
[Mac898/quest-kexec](https://github.com/Mac898/quest-kexec). Only what this project builds or runs is here. Licence:
GPL-2.0 ([LICENSE](LICENSE)), as upstream.

| Path | What |
|---|---|
| `module/loader.c`, `transition.S`, `handoff.c`, `selfcheck.c` | the loader: the jump, the hand-over of the app's files, the self-check |
| `module/ion_secmap.c` | a helper that lists the memory Android's secure side owns, before the jump |
| `module/marker_read.c` | a helper that reads Linux's last log from RAM, after the return |
| `module/tests/` | tests that run on a PC |
| `groups.json`, `groups.py`, `kernel-exports.txt` | the Android kernels a loader is built for |
| `build.sh` | builds every group |
| `reviewed.sha256` | builds that passed the project's safety review |
| `tools/` | scripts `apk/boot.py` uses to lay out the boot files |

## Kernel groups and the self-check

Meta [publishes the source](https://github.com/facebookincubator/oculus-linux-kernel) of the Quest 2's Android kernels.
Kernels whose exported symbols are identical form a *group*, and one loader build works for all of a group. Android
refuses to load a loader of another group.

Before a launch changes anything, the loader checks itself against the running kernel: the internal structures it relies
on, the memory it needs, the devices and the files. Every refusal is a kernel log line `quest_kexec: selfcheck: refused:
...` with what was found and what was expected. On a kernel no group lists, the app warns and the self-check decides.

## Building

The Yocto build does it ([docs/building.md](../docs/building.md)). For the loader alone:

```sh
loader/build.sh --out DIR [GROUP ...]
```

It needs git, make, clang, lld, llvm, an `aarch64-linux-gnu-` binutils, flex, bison, bc, Python 3, kmod and about 2 GB, and
downloads Meta's kernel source once. It stops if a kernel's symbols differ from `groups.json`. Give the output to the app
build as `LOADER_BUILD_MAP`. Loaders that are not in `reviewed.sha256` are marked "pending", and the app build then needs
`ALLOW_UNREVIEWED=1`.

The tests run with `make -C loader/module/tests/btf`, and likewise for `linuxlog`, `secmap` and `unwind`.
`module/tests/kernel` checks a built module against the symbols and type information of any other kernel, without a headset.

## Adding a kernel group

1. When Meta publishes a new build, build it and compare its `crcs.txt` with the existing groups.
2. If it matches one, add it to that group's `published_builds`.
3. Otherwise add a group with its `build_commit`, `crcset`, `module_layout_crc` and `known_releases`. Compare the loader's
   code with an existing group's before it runs on a headset.
