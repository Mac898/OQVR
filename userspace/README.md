# userspace/

Programs and build recipes for the headset. Each directory builds into `out/` beside its recipe (`OUT` sets another
directory); nothing needs root. The container builds take `APT_CACHE=DIR` to share one .deb cache between them (run
them one at a time then).

| Directory | What it builds |
|---|---|
| [turnip/](turnip/README.md) | Mesa's Turnip Vulkan driver for the Adreno 650, with the glibc it runs on |
| [monado/](monado/README.md) | Monado with the Quest 2 driver and panel target (`patches/`), the oqvr-xrtest client and the optics file generator, bundled with Turnip |
| [slam/](slam/README.md) | The SLAM add-on for 6DoF head tracking: Basalt's VIT library with static OpenCV, and the SLAM-enabled Monado runtime for the Monado bundle |
| [wivrn/](wivrn/README.md) | The WiVRn streaming client as a native Linux OpenXR app (V4L2 hardware decoding, FFmpeg fallback), bundled with Monado (`patches/`) |
| [oqvr-cam/](oqvr-cam/README.md) | Capture tool for the four tracking cameras |
| [oqvr-ctrllink/](oqvr-ctrllink/README.md) | Touch controller link tool: reports, the controllers' calibration read, LED timing |
| [oqvr-gpu/](oqvr-gpu/README.md) | First-open and command-submission test for the GPU |
| [ssh/](ssh/README.md) | Key-only SSH over Wi-Fi behind a `wlan0` ingress filter |

The bundles carry their own glibc and the tools are static, so all of it runs on the BusyBox initramfs from `/tmp`. Serve them with
`tools/serve-usb.py --dir <out dir>`, fetch them on the headset with `wget`, and check them with `sha256sum -c` before
use.
