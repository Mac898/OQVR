# Building

Everything in this repository builds rootless on an x86-64 Linux host, in this order. Each step links to the README
with the options. The outputs go to each directory's `out/`.

## Requirements

- `podman` (rootless), and `qemu-user-static` or `qemu-user-binfmt` with an aarch64 binfmt handler, for the arm64
  containers.
- Python 3, `git`, `curl`, and an `aarch64-linux-gnu-` cross compiler for the kernel.
- `squashfs-tools` 4.6 or later (`sqfstar`) for the root image.
- Network access to the Alpine and Debian package mirrors and snapshots, kernel.org, busybox.net, ffmpeg.org, GitHub
  and GitLab. Each README lists its sources.

## 1. Host setup

`host/host-setup.sh` installs podman, qemu binfmt and lz4 and sets up rootless podman. It needs root, so you run it
yourself; read it first ([host/host-setup.sh](../host/host-setup.sh)). The `--nfs` option is not needed to build.

## 2. Kernel and modules

`kernel/build.sh` applies the series to Linux v6.18.55 and builds `Image`, the device tree blob and the modules. The
tested kernel is the one built with `--debug`. Details: [kernel/README.md](../kernel/README.md#building).

The modules end up in `out/modules/lib/modules/<release>`. The root image takes them as a tarball, and the
release's module list for `tools/dev` is [kernel/modules-allow.txt](../kernel/modules-allow.txt).

## 3. Initramfs

`initramfs/build-static-tools.sh` builds BusyBox and kexec, `initramfs/build-oqvr-sleepd.sh` builds the power key's
daemon, and `initramfs/build.py` packs them with `init.sh` and the shell programs into a gzip cpio of at most 2 MiB.
For an initramfs that starts Linux without a PC attached it also takes `--bringup-plan` and `--boot-modules`; for the
GPU firmware nothing more is needed: the app copies the headset's own Adreno 650 files from Android at each launch
(the `files` stage, [docs/initramfs.md](initramfs.md)). `--firmware-dir` bakes them into the initramfs instead, for
development without the app; such an initramfs is not redistributable. Details:
[initramfs/README.md](../initramfs/README.md).

## 4. Userspace bundles

Each builds in a container and writes a bundle with a `SHA256SUMS`. Build them in this order, one at a time.

1. Turnip: [userspace/turnip/](../userspace/turnip/README.md).
2. The SLAM add-on, for 6DoF head tracking: [userspace/slam/](../userspace/slam/README.md). It builds Basalt and a
   SLAM-enabled Monado runtime.
3. Monado: [userspace/monado/](../userspace/monado/README.md). With `RUNTIME=` pointing at the add-on's runtime, the
   bundle has head tracking.
4. The WiVRn client: [userspace/wivrn/](../userspace/wivrn/README.md).
5. The controller link tool: [userspace/oqvr-ctrllink/](../userspace/oqvr-ctrllink/README.md).
6. SSH over Wi-Fi: [userspace/ssh/](../userspace/ssh/README.md). The bundle holds no keys.

The camera and GPU test tools ([oqvr-cam](../userspace/oqvr-cam/README.md), [oqvr-gpu](../userspace/oqvr-gpu/README.md))
are not part of the root image.

## 5. Root filesystem and root image

`rootfs/build.sh` builds the stage-2 Alpine tarball ([rootfs/README.md](../rootfs/README.md)). `rootfs/build-image.py`
then packs it with the module tarball, the bundles from step 4, the lobby program and the controller tool into the
read-only squashfs the app carries. Without `--dev` it holds no firmware and nothing per unit
([rootfs/README.md](../rootfs/README.md#the-release-root-image-build-imagepy)).

## 6. The PC server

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

## 7. The APK

`apk/build.sh` takes the root image and a boot directory (kernel, initramfs, device tree, loader parameters and the
loaders from [quest-kexec](https://github.com/Mac898/quest-kexec)) and writes `apk/out/open-quest-vr.apk`.

- **Test key.** Without a keystore the first build makes a throwaway EC key in `apk/out/test-key` and reuses it. Never
  sign a release with it.
- **Release key.** `RELEASE=1` takes your own keystore, its password file and the expected certificate hash;
  `apk/release-key-new.sh` makes such a key. The key never goes in a repository.

Android refuses to update an app signed with another key, so a test build is uninstalled before a release goes on.
The options, the boot directory's layout and the installer are in [apk/README.md](../apk/README.md).
