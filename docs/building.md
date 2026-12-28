# Building

One command builds everything the headset runs. The boot directory and the app are made from its output, and the PC server
is built on its own. You need an x86-64 Linux PC with rootless `podman`, `curl`, `git` and Python 3, about 13 GB of disk,
network access, and under two hours for the first build.

## 1. Host setup

[host/host-setup.sh](../host/host-setup.sh) installs podman, qemu binfmt and lz4. It needs root: read it, then run it
yourself. Building does not need its `--nfs` option.

## 2. The Yocto build

```sh
meta-oqvr/build.sh
```

It builds the kernel, initramfs, loader, root image and every VR program into a release set with a manifest. Options, such
as limits for memory and CPU or a build with docker, are in [meta-oqvr/](../meta-oqvr/README.md#options). To work on one
part alone, use `kernel/build.sh` ([kernel/](../kernel/README.md#building)) or `loader/build.sh`
([loader/](../loader/README.md#building)).

## 3. Boot directory

The app needs the headset's memory map, read in Android:

```sh
adb shell su -c 'cat /proc/iomem' > iomem.txt
D=meta-oqvr/out/work/build/tmp/deploy/images/quest2
R=$D/oqvr-release/$(cat $D/oqvr-release/latest)
apk/boot.py --out boot --kernel $R/Image --initramfs $R/mainline-init.cpio.gz \
    --dtb $R/sm8250-oculus-hollywood.dtb --modules $R/modules-quest2.tar.gz --iomem iomem.txt
```

## 4. The app

```sh
ROOTFS=$R/oqvr-image-quest2.rootfs.squashfs BOOT=boot LOADER_BUILD_MAP=$D/oqvr-loader \
    VERSION_NAME=0.6.1 VERSION_CODE=24 apk/build.sh
```

The result is `apk/out/open-quest-vr.apk`. Loaders that you built yourself are not in the project's list of reviewed ones,
so add `ALLOW_UNREVIEWED=1`. The other options, signing keys and the installer are in [apk/](../apk/README.md#building).

## 5. The PC server

The headset speaks the same protocol as a stock WiVRn v26.11 server, and streams from one
(built from WiVRn's own source and tried on a table with HEVC; the Flatpak has not been tried). Older versions refuse it with "Incompatible
server version". This project's server is better in these points:

| Without the patches | What you notice |
|---|---|
| `0020` | the session ends when the headset sleeps and no application runs on the PC |
| `0021` | the PC's sound stays on its own output until you choose WiVRn's |
| `0033` | the first recentre can be off by your last turn of the head; press again |
| `0037` | with an AMD or Intel graphics card, lowering the bitrate during a stream has almost no effect |
| `0013` | a slow network can make the PC's sound stutter |
| `0022`, `0023` | a little more delay while the decoding time varies |
| `0012` | applications are not told when the headset loses its position |

There is no prebuilt one. On Ubuntu 26.04 one script builds it, from the same source as the headset's client. It needs
podman and the network and installs nothing on the PC:

```sh
userspace/wivrn/server-build.sh
```

1. The programs only run from the path they were built for, `userspace/wivrn/out/server/prefix`. `OUT=` chooses another.
2. Stop the server you run now, and its dashboard. Start `bin/wivrn-server` from the new path.
3. If the headset does not connect by itself, pair it again with that folder's `wivrnctl pair`.
4. Where a game's launch options name an `openxr_wivrn.json`, change it to the new server's.

Another Debian or Ubuntu needs its own image (`IMAGE=`). On other distributions get the source and build it by hand:

```sh
userspace/wivrn/server-build.sh source wivrn-src
cmake -S wivrn-src -B wivrn-build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DWIVRN_BUILD_CLIENT=OFF \
    -DWIVRN_BUILD_SERVER=ON -DWIVRN_BUILD_DASHBOARD=OFF -DWIVRN_BUILD_WIVRNCTL=ON -DGIT_DESC=v26.11-quest2 \
    -DGIT_COMMIT=b0c05813fec30edaca338ece79ab9910999dff87
cmake --build wivrn-build
```

WiVRn's documentation lists the packages it needs.
