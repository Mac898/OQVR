# rootfs/

The stage-2 rootfs: an Alpine (stable, pinned branch) aarch64 userland (Python, strace, tcpdump,
Mesa Turnip, Vulkan tools, ...) that `tools/dev s2-up` unpacks into a tmpfs and chroots into. Built
rootlessly (podman with an emulated arm64 container via qemu binfmt); GPL-3.0-or-later. The initramfs
it runs on top of is in [initramfs/](../initramfs/README.md).

Requirements: `podman`, `qemu-user-static`/`qemu-user-binfmt` with an aarch64 binfmt handler,
Python 3, network access to the Alpine mirror. `host/host-setup.sh` installs and checks the host side.

```
rootfs/build.sh [NAME]      # -> rootfs/out/NAME.tar.gz (+ .sha256, .manifest.txt), stage2-latest.tar.gz link
```

`build.sh` runs `build-in-container.sh` in an arm64 `alpine:3.23` container pinned by digest. `STAGE2_IMAGE` or
`BUILD_IMAGE`, `ALPINE_BRANCH` and `ALPINE_MIRROR` override the image, repository branch and mirror (3.24 fails the
lavapipe self-test under qemu). The container script:

- installs `packages.txt` with `apk --root`;
- removes tools that can write hardware state (mkfs, partitioning, flash, `i2cset`, `setpci`, watchdog, `fbset`,
  `vkcube`, ...; see `STRIP`);
- builds the headless Vulkan compute check `/usr/local/bin/vk-compute-smoke` (`vkcompute/`, tested on lavapipe in
  the container);
- writes a manifest with the package versions.

`apk` installs the mirror's current packages, so two builds differ. `stage2-manifest.txt` is the manifest of the
stage-2 tarball the release image was built from: the Alpine release and every package with its version.

The tarball is `.tar.gz` because the target's BusyBox 1.36.1 `tar` has no zstd support. Serve it with
`tools/serve-usb.py` and fetch it with `tools/dev s2-up`.

## The release root image (`build-image.py`)

```
rootfs/build-image.py --stage2 out/NAME.tar.gz --modules modules.tar.gz \
    --bundle opt/oqvr=oqvr-wv.tar.xz --bundle opt/oqvr=oqvr-ssh.tar.xz --bundle opt/oqvr=oqvr-slam.tar.xz \
    --file opt/oqvr/bin/oqvr-cam=OQVR_CAM:0755 --file opt/oqvr/bin/oqvr-ctrllink=CTRLLINK:0755 \
    --file opt/oqvr/lobby=../userspace/wivrn/lobby:0755 --file opt/oqvr/bin/oqvr-tcal=../userspace/slam/oqvr-tcal:0755 \
    --out DIR
```

The read-only root the headset mounts at `/stage2` when it comes up without a host: the stage-2 rootfs as built above,
the kernel's module tree at `/lib/modules/<release>`, the client bundles under `/opt/oqvr`, the lobby program
`/opt/oqvr/lobby` and the tools the bring-up runs from it (such as `/opt/oqvr/bin/oqvr-ctrllink`,
[../userspace/oqvr-ctrllink](../userspace/oqvr-ctrllink/README.md)), in one squashfs (gzip: the headset kernel has the zlib decompressor only; 128 KiB blocks, no xattrs,
every time fixed, so the same inputs and squashfs-tools give the same bytes). It goes into the app as
`assets/qkx/rootfs.sqfs` ([apk/](../apk/README.md)).

- **No firmware and nothing per unit inside.** The module tree's `firmware/` directory is left empty (it stays as the
  mount point): the GPU, video, DSP and Wi-Fi firmware and the headset's calibration are read off the headset itself
  at run time. The builder refuses any path that looks like firmware, calibration, a key or a network credential.
- **No password login.** Every account of the stage-2 root is locked (`*` in `etc/shadow` and `etc/passwd`); the
  Alpine root comes with an empty root password. A root password reaches the headset only as a hash, at run time.
- `--dev` builds a development image for one's own headset instead: the module tree's `firmware/` is kept as the
  modules tarball has it, and each `--dev-file DEST=SRC[:MODE]` is added even where its path looks private (for
  example `opt/oqvr/user-default/optics.json`, a default the bring-up copies to `/etc/oqvr/user` when the user has none).
  Every other private path is still refused. `IMAGE-INFO.txt` says so on its first line. Such an image holds the
  device's firmware and per-unit files: keep it to yourself; never publish or ship it.
- The tar stream is built in Python and fed to `sqfstar` (squashfs-tools 4.6 or later), so owners, modes and links of
  the stage-2 rootfs are kept without root; bundle and file entries are owned by root.
- Output: `rootfs.sqfs`, `rootfs.sqfs.sha256`, `IMAGE-INFO.txt` (every input with its sha256, also inside the image as
  `/opt/oqvr/IMAGE-INFO.txt`) and `CONTENTS.txt` (every path with type, mode, owner, size).
