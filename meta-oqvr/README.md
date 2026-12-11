# meta-oqvr

Yocto layer for the Quest 2 native Linux VR stack: Yocto 6.0 "Wrynose" (LTS) + meta-openembedded, built with
kas in a container pinned by digest. The goal is one command that builds every artifact (kernel, DTB, modules,
initramfs, loader, root image, userspace bundles) reproducibly and writes one manifest of their sha256.

State: the third step. The layer builds the cross toolchain, a minimal glibc root image (busybox base), the
leaf tools (`oqvr-ctrllink`, `oqvr-cam`, `oqvr-vdec`, the lobby script and the SSH bundle `oqvr-ssh.tar.xz`:
dropbear, nft, the wlan0 filter) and Turnip (`turnip.tar.xz`). The kernel, initramfs, loader and the other bundles
are still built by their own scripts (`kernel/build.sh`, `initramfs/build.py`, `loader/build.sh`,
`userspace/*/build.sh`) and move into recipes one at a time; the image is compared with the current root image by its
listing at each step.

Until the release root switches to this distribution, every leaf tool is a static binary and every bundle keeps
the name, layout and `SHA256SUMS` of today's, so the current root takes them as they are. A bundle that carries its
own glibc (Turnip) carries this distribution's. Each is deployed with a `SHA256SUMS` in
`deploy/images/quest2/<recipe>/` (class `oqvr-deploy`) and listed in the release manifest.

## Build

Needs rootless podman (or docker) and `curl`. The first build of the current image takes about 13 GB (build
directory 7 GB, downloads 1.3 GB, shared state 4 GB) and under two hours at the default parallelism; later builds
reuse the shared state.

```sh
meta-oqvr/build.sh fetch     # download every source (optional; build does it too)
meta-oqvr/build.sh           # bitbake oqvr-release
```

`WORK` (layer checkouts, bitbake build directory) and `CACHE` (downloads, shared state, the kas-container script)
default to `meta-oqvr/out/`. Parallelism defaults to 2 bitbake tasks with `make -j 3`; set `BB_NUMBER_THREADS`
and `PARALLEL_MAKE` to change it. bitbake stops starting tasks when the build's file system has less than
`OQVR_DISK_MIN` free (default 8G) and aborts below `OQVR_DISK_HALT` (4G).

`LAYERS` adds layers to the build, for example a local configuration layer that sets `OQVR_SSH_HOST_NET` or adds
recipes of your own. Each entry is a layer directory, or `TREE:PATH` for the layer `TREE/PATH` when its recipes take
sources from elsewhere in `TREE`. That directory is mounted read-only in the build container, nothing else of the host;
the release manifest records its git commit.

Outputs: `WORK/build/tmp/deploy/images/quest2/`, with the release set in `oqvr-release/<id>/` (`<id>` = the first
16 hex digits of the manifest's sha256; `oqvr-release/latest` names the newest) and `manifest.json` listing each
artifact's role, recipe, name, sha256 and size, plus the commit of every layer.

## Reproducibility

oe-core builds reproducibly; the distro fixes the remaining inputs: `SOURCE_DATE_EPOCH_FALLBACK` and the root
image timestamp (2026-01-01 00:00:00 UTC), neutral kernel build user and host, uninative for host independence.
Every layer is pinned to a commit in `kas/oqvr.yml`, the kas container by digest and the kas-container script by
sha256 in `build.sh`.

## Layout

| Path | What |
|---|---|
| build.sh | the build entry point (kas-container, pinned) |
| kas/oqvr.yml | kas project: machine, distro, target, every layer pinned |
| conf/layer.conf | the layer; `OQVR_TOP` = the repository root, where recipes take their sources |
| conf/distro/oqvr.conf | glibc, usrmerge, busybox init as fallback, reproducible, licence manifests, host load |
| conf/machine/quest2.conf | Cortex-A76/A55 tune (A77+A55 hardware), squashfs (gzip, 128 KiB blocks, no xattrs) |
| recipes-core/images/oqvr-image.bb | the release root image (rootfs.sqfs) |
| classes/oqvr-deploy.bbclass | deploys a recipe's release files and their `SHA256SUMS` |
| recipes-oqvr/oqvr-ctrllink | the controller tool, from `userspace/oqvr-ctrllink/` |
| recipes-oqvr/oqvr-cam, oqvr-vdec | the camera capture and decoder test tools (static; uapi from linux-libc-headers) |
| recipes-oqvr/oqvr-lobby | the lobby script, from `userspace/wivrn/lobby` |
| recipes-oqvr/oqvr-ssh | static dropbear and nft from the tarballs `userspace/ssh/SOURCES` pins, and the bundle (`userspace/ssh/bundle.py`; the rule listing by the native nft in a private namespace); `OQVR_SSH_HOST_NET` (default `lease`) |
| recipes-core/libxcrypt | the static libcrypt the bundle's dropbear links |
| classes/oqvr-bundle.bbclass | bundle helpers: `SHA256SUMS`, the reproducible tarball, the library check |
| recipes-oqvr/oqvr-turnip | Turnip from the Mesa commit and options of `userspace/turnip/build.sh` (plus `-Dtools=drm-shim`): `turnip.tar.xz` in its layout (glibc, libdrm and zlib of this distribution); Mesa's Vulkan and DRM uapi headers in the sysroot; Mesa's noop msm shim deployed for tests |
| recipes-oqvr/oqvr-release | the release set and its manifest |
| conf/templates/default | plain `oe-init-build-env` setup without kas |

Planned recipes, in order: Monado and the SLAM stack (Basalt); WiVRn (its CMake FetchContent
sources in SRC_URI); `linux-oqvr` (v6.18 + `kernel/patches/`, the tested config), `oqvr-initramfs` and
`oqvr-loader` (`loader/build.sh` against the Android kernel source); then the release image switches over.
