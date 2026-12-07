# userspace/

Programs and build recipes for the headset. How they run together on the headset is in
[docs/userspace.md](../docs/userspace.md).

| Directory | What it builds |
|---|---|
| [turnip/](turnip/README.md) | Mesa's Turnip Vulkan driver for the Adreno 650, with the glibc it runs on |
| [monado/](monado/README.md) | Monado with the Quest 2 driver and panel target, the oqvr-xrtest client and the optics file generator, bundled with Turnip |
| [slam/](slam/README.md) | The SLAM add-on for 6DoF head tracking: Basalt's VIT library and the SLAM-enabled Monado runtime; the `oqvr-tcal` calibration check |
| [wivrn/](wivrn/README.md) | The WiVRn streaming client as a native Linux OpenXR application, bundled with Monado; the `lobby` start program |
| [oqvr-cam/](oqvr-cam/README.md) | Capture tool for the four tracking cameras |
| [oqvr-ctrllink/](oqvr-ctrllink/README.md) | Touch controller tool: reports, the controllers' calibration read, LED timing |
| [oqvr-gpu/](oqvr-gpu/README.md) | First-open and command-submission test for the GPU |
| [oqvr-vdec/](oqvr-vdec/oqvr-vdec.c) | V4L2 decoder test for the video core, and a bundle of test streams (usage at the top of `build.sh` and `oqvr-vdec.c`) |
| [ssh/](ssh/README.md) | Root SSH over Wi-Fi behind a `wlan0` ingress filter |

## Building

Each recipe is a `build.sh` that writes into `out/` beside it. `OUT` sets another directory. Nothing needs root.

The bundles (Turnip, Monado, SLAM, WiVRn) cross-build for aarch64 in one `debian:trixie` image pinned by digest,
under rootless `podman`. Build `turnip/` first, then `monado/`, then `wivrn/`. Monado copies the Turnip bundle and
WiVRn the Monado bundle, each after checking it against its `SHA256SUMS`. For 6DoF head tracking, build `slam/`
before `monado/` and pass its runtime with `RUNTIME` ([slam/](slam/README.md)). The switches they share:

- `DEBIAN_SNAPSHOT`: the Debian archive time the packages come from, `YYYYMMDDTHHMMSSZ` on snapshot.debian.org.
  The default is the pinned image's time. `live` uses the current mirrors.
- `APT_CACHE=DIR`: one `.deb` cache shared between builds. Run the builds one at a time when they share it.
- `IMAGE` replaces the build image. `BUILD_JOBS` sets the parallel jobs (default `nproc`).

The builds are reproducible: a fixed `SOURCE_DATE_EPOCH`, source paths mapped, and a sorted tarball with fixed owner
and mtime. Each bundle's `BUILD-INFO.txt` records the snapshot and the package versions used.

The small tools (`oqvr-cam`, `oqvr-gpu`, `oqvr-vdec`) are static aarch64 binaries built with the host's
`aarch64-linux-gnu-gcc` (`CROSS` sets another prefix). They need `KSRC`, a Linux 6.18 source tree for the uapi
headers; the tree `kernel/build.sh` uses works. `oqvr-ctrllink` and `ssh` build in their own pinned containers.

## Getting a build onto the headset

The bundles carry their own glibc and the tools are static, so all of it runs from `/tmp` on the BusyBox initramfs.
Serve an output directory over the USB link with `tools/serve-usb.py --dir <out dir>`, fetch it on the headset with
`wget` from `http://10.42.0.1:8000/`, and check it with `sha256sum -c` against its `SHA256SUMS` before use.
