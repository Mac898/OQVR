# Building

Everything in this repository builds rootless on an x86-64 Linux host, in this order. Each step links to the README
with the options. The outputs go to each directory's `out/`.

## Requirements

- `podman` (rootless), and `qemu-user-static` or `qemu-user-binfmt` with an aarch64 binfmt handler, for the arm64
  containers.
- Python 3, `git`, `curl`, and an `aarch64-linux-gnu-` cross compiler for the kernel.
- For the kexec loader: `clang`, `ld.lld` and `llvm-nm`, `flex`, `bison`, `bc` and `modinfo` (kmod), plus the
  `aarch64-linux-gnu-` binutils.
- `squashfs-tools` 4.6 or later (`sqfstar`) for the root image.
- Network access to the Alpine and Debian package mirrors and snapshots, kernel.org, busybox.net, ffmpeg.org, GitHub
  and GitLab. Each README lists its sources.

## 1. Host setup

`host/host-setup.sh` installs podman, qemu binfmt and lz4 and sets up rootless podman. It needs root, so you run it
yourself; read it first ([host/host-setup.sh](../host/host-setup.sh)). The `--nfs` option is not needed to build.

## 2. Kernel and modules

`kernel/build.sh` applies the series to Linux v6.18.55 and builds `Image`, the device tree blob and the modules. The
tested kernel is the one built with `--debug`. Details: [kernel/README.md](../kernel/README.md#building).

The release kernel was built with these values, which a byte-identical rebuild of the same tree needs:

```sh
KBUILD_BUILD_TIMESTAMP='Thu Jan  1 00:00:00 UTC 2026' KBUILD_BUILD_VERSION=1 \
KBUILD_BUILD_USER=mac KBUILD_BUILD_HOST=mac-desktop
```

Its release string is `6.18.55-00109-g48c4cdec5347`. The suffix is the git hash of the applied series, so a tree made
with `git am` gets its own release string, and its modules differ from the release's in their version magic.

The modules end up in `out/modules/lib/modules/<release>`. The root image and the initramfs take them as a tarball
with an empty `firmware/` directory, the mount point for the headset's own firmware:

```sh
rel=$(ls out/modules/lib/modules)
rm -f out/modules/lib/modules/$rel/build
mkdir -p out/modules/lib/modules/$rel/firmware
tar -C out/modules --sort=name --owner=0 --group=0 --numeric-owner --mtime='2026-10-26 22:00' -cf - lib \
    | gzip -n -9 > modules.tar.gz
```

The release's module list for `tools/dev` is [kernel/modules-allow.txt](../kernel/modules-allow.txt).

## 3. Userspace bundles

Each builds in a container and writes a bundle with a `SHA256SUMS`. Build them in this order, one at a time.

1. Turnip: [userspace/turnip/](../userspace/turnip/README.md).
2. The SLAM add-on, for 6DoF head tracking: [userspace/slam/](../userspace/slam/README.md). It builds Basalt and a
   SLAM-enabled Monado runtime.
3. Monado: [userspace/monado/](../userspace/monado/README.md), with `RUNTIME=` pointing at the add-on's runtime. The
   release uses that runtime.
4. The WiVRn client: [userspace/wivrn/](../userspace/wivrn/README.md). It writes `oqvr-wv.tar.xz`, the bundle the
   lobby runs, with the run script, the volume tool and the Monado bundle's runtime.
5. The camera tool: [userspace/oqvr-cam/](../userspace/oqvr-cam/README.md). 6DoF tracking drives the cameras with it.
6. The controller link tool: [userspace/oqvr-ctrllink/](../userspace/oqvr-ctrllink/README.md).
7. SSH over Wi-Fi: [userspace/ssh/](../userspace/ssh/README.md). The bundle holds no keys.

The GPU test tool ([oqvr-gpu](../userspace/oqvr-gpu/README.md)) is not part of the root image.

## 4. Root filesystem and root image

`rootfs/build.sh` builds the stage-2 Alpine tarball ([rootfs/README.md](../rootfs/README.md)). Alpine's mirror moves,
so the packages can differ from the release's; [rootfs/stage2-manifest.txt](../rootfs/stage2-manifest.txt) lists the
versions it shipped. `rootfs/build-image.py` then packs the tarball with the modules tarball, the bundles from step 3,
the lobby `userspace/wivrn/lobby`, `oqvr-cam`, `oqvr-ctrllink` and the tracking calibration's checker
`userspace/slam/oqvr-tcal` into the read-only squashfs the app carries (the command is in
[rootfs/README.md](../rootfs/README.md#the-release-root-image-build-imagepy)). Without `--dev` it holds no firmware and
nothing per unit. Keep its sha256: the initramfs pins it.

## 5. Initramfs

`initramfs/build-static-tools.sh` builds BusyBox and kexec, `initramfs/build-oqvr-sleepd.sh` builds the power key's
daemon, and `initramfs/build.py` packs them with `init.sh` and the shell programs into a gzip cpio of at most 2 MiB.
The release's initramfs starts Linux without a PC attached:

```sh
initramfs/build.py --sleepd oqvr-sleepd --bringup-plan initramfs/bringup.plan \
    --boot-modules modules.tar.gz --root-sha <sha256 of rootfs.sqfs> --output initramfs.cpio.gz
```

`bringup.plan` lists the release kernel's modules with their sha256. For a kernel of your own,
`initramfs/plan_repin.py bringup.plan modules.tar.gz my.plan` takes the new hashes and release from your tarball.
The GPU firmware needs nothing more: the app copies the headset's own Adreno 650 files from Android at each launch
(the `files` stage, [docs/initramfs.md](initramfs.md)). `--firmware-dir` bakes them into the initramfs instead, for
development without the app; such an initramfs is not redistributable. Details:
[initramfs/README.md](../initramfs/README.md).

## 6. Kexec loader

```sh
loader/build.sh --out loader/out
```

`loader/build.sh` builds the kexec loader (`quest_kexec.ko`) and its two helper modules once for each Quest 2 Android
kernel group in [loader/groups.json](../loader/groups.json), against Meta's published kernel source
([oculus-linux-kernel](https://github.com/facebookincubator/oculus-linux-kernel), downloaded on the first run;
`--reference DIR` borrows the objects of a clone you already have, `--kernel-git DIR` keeps the cache elsewhere). It
writes the loader map the APK takes: `loader/out/loaders.json` and `loader/out/<group>/*.ko`. It stops if a group's
CRCs or release string differ from `groups.json`. This step is independent of steps 2 to 5. Details, and how a group
is added: [loader/README.md](../loader/README.md).

## 7. Boot directory

```sh
apk/boot.py --out boot --kernel Image --initramfs initramfs.cpio.gz --dtb sm8250-oculus-hollywood.dtb --iomem iomem.txt
```

`apk/boot.py` makes the Launch's boot directory from `Image`, the initramfs and the device tree blob: the kernel placed
by the loader's `tools/prepare.py` (in [loader/](../loader/README.md)), the userspace handoff's reservations
(`loader/tools/handoff-dtb.sh`), the initrd range sized for the initramfs plus the 32 KiB settings slot, the release's
command line (`apk/cmdline.txt`) and the loader's parameters (`apk/loader-params.txt`). It needs `/proc/iomem` from
Android on your headset (`adb shell su -c 'cat /proc/iomem' > iomem.txt`). Details: [apk/README.md](../apk/README.md).
A kernel with another release string needs `firmware_class.path` in `cmdline.txt` changed to match.

## 8. The APK

```sh
ROOTFS=rootfs.sqfs BOOT=boot LOADER_BUILD_MAP=loader/out VERSION_NAME=0.5.0 VERSION_CODE=16 apk/build.sh
```

`apk/build.sh` takes the root image, the boot directory and the loader map (step 6), and writes
`apk/out/open-quest-vr.apk`. A map whose loaders are not listed in `loader/reviewed.sha256` needs `ALLOW_UNREVIEWED=1`
(a development build: your own toolchain gives other sha256s than the project's reviewed builds).
`FIRMWARE` defaults to [apk/firmware.txt](../apk/firmware.txt), the firmware files the release kernel loads; the app
copies only headset files that match it. `apk/firmware_list.py` makes such a list from a modules tarball that holds
firmware. `USER_SLOT` (default 32768) must equal the slot `boot.py` sized the initrd range for. The build ends with
`handoff_fit.py`, which checks that the APK's block map fits the loader's handoff region.

- **Test key.** Without a keystore the first build makes a throwaway EC key in `apk/out/test-key` and reuses it. Never
  sign a release with it.
- **Release key.** `RELEASE=1` takes your own keystore, its password file and the expected certificate hash;
  `apk/release-key-new.sh` makes such a key. The key never goes in a repository.

Android refuses to update an app signed with another key, so a test build is uninstalled before a release goes on.
The options, the boot directory's layout and the installer are in [apk/README.md](../apk/README.md).

## 9. The PC server

The WiVRn server is built on the PC from upstream WiVRn at the commit the client patches apply to
(`ea57db02f4ad5cfcd7d05d5e6d29fdd17faacdfe`, v26.9-124), with the series applied. The server patches are 0012, 0013 and
0020-0023; the others change the client only and apply to the same tree
([userspace/wivrn/README.md](../userspace/wivrn/README.md)). No prebuilt server is offered. With them the
server keeps its session while the headset sleeps, makes the headset's speaker the PC's default output while it is
connected, and plans display times with less wait for a decoder with a long tail.

```sh
git clone https://github.com/WiVRn/WiVRn.git
cd WiVRn
git checkout ea57db02f4ad5cfcd7d05d5e6d29fdd17faacdfe
while read p; do git apply /path/to/open-quest-vr/userspace/wivrn/patches/$p; done \
    < /path/to/open-quest-vr/userspace/wivrn/patches/series
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DWIVRN_BUILD_CLIENT=OFF -DWIVRN_BUILD_SERVER=ON \
    -DWIVRN_BUILD_DASHBOARD=OFF -DWIVRN_BUILD_WIVRNCTL=ON
cmake --build build
```

The build dependencies (encoders, PipeWire, Avahi, Vulkan and so on) are those listed in WiVRn's own documentation
for this commit.
