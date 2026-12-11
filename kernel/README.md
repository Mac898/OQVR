# Kernel

Mainline Linux for the Oculus Quest 2 (codename "hollywood", Qualcomm XR2 / SM8250), as a patch series on top of
Linux v6.18.55 (linux-stable). What works is in the support table of the [top-level README](../README.md#status).

The [quest-kexec boot loader](https://github.com/Mac898/quest-kexec) starts the kernel from the running Android
system. The kernel relies on the state Android, the secure firmware and the remote processors leave behind, and
leaves most of that hardware alone.

## Layout

| Path | Contents |
|---|---|
| `patches/` | The main series (106 patches), `git format-patch` output, applied in the order of `patches/series`. |
| `patches-debug/` | Diagnostic series (9 patches) on top of the main one, in the order of `patches-debug/series`. |
| `build.sh` | Applies the series to v6.18.55, configures and builds `Image`, the DTB and the modules. |
| `modules-allow.txt` | The release's modules in load order with their sha256, for `tools/dev mod-load`. |

What each patch does is in [PATCHES.md](PATCHES.md).

The kernel tested on the device, and the one in the beta images, is `patches/` plus `patches-debug/`. The main
series alone has not run on the device. It lacks only what debug patches 03, 05, 07, 08 and 09 do by default:
register reads, a read-only sysfs file and log lines in the display, GPU, camera and video drivers. Among them is a
25 ms register read loop that debug patch 03 runs on a workqueue at the first frame.

## Building

```sh
# clone linux-stable v6.18.55 (shallow), apply, build into ./out
./build.sh --fetch ~/src/linux-quest2 --out out

# or use an existing linux-stable checkout that has the v6.18.55 tag
./build.sh --src ~/src/linux-stable --out out --jobs 16
```

Exactly one source is needed: `--src DIR` (a clean checkout with the tag), `--fetch DIR` (shallow clone) or
`--tarball DIR` (the release tarball from kernel.org). Options:

| Option | Effect |
|---|---|
| `--debug` | Also apply `patches-debug/` and add `quest2-diag.config`. This builds the tested kernel, the one in the beta images, and its `.config` is the tested configuration. |
| `--out DIR` | Output directory (default `./out`): `Image`, the DTB, `config`, `System.map`, `modules/`. |
| `--obj DIR` | Build tree (default `OUT/build`). |
| `--config FILE` | Start from a complete `.config` with `olddefconfig` instead of defconfig and the fragments, to rebuild a kernel whose `.config` was kept. |
| `--jobs N` | Parallel make jobs (default `nproc`). |
| `--branch NAME` | Branch to create in the source tree (default `quest2-6.18.55`, or `quest2-6.18.55-debug`). |
| `--no-apply` | Build the tree as checked out. It must already carry the series. |

Bluetooth is not in the default build. `quest2-bt.config` (patch 100) adds it on top of the other fragments.

Without `--debug` the `.config` differs from the tested one only in the options of `quest2-diag.config` and those
that follow from them.

The cross compiler defaults to `aarch64-linux-gnu-`. Set `CROSS_COMPILE` for another prefix, or `LLVM=1` to build
with clang. For a reproducible build, also set fixed `KBUILD_BUILD_TIMESTAMP`, `KBUILD_BUILD_VERSION`,
`KBUILD_BUILD_USER` and `KBUILD_BUILD_HOST` values of your own. Give the timestamp in a form `date -d` parses (for
example with a numeric zone, `+1100`), or the built-in initramfs gets the wall-clock time.

By hand:

```sh
git checkout -b quest2 v6.18.55
git am /path/to/kernel/patches/*.patch
make ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- O=../build \
     defconfig quest2.config quest2-iter.config quest2-gpu.config quest2-smmu.config \
     quest2-audio.config
make ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- O=../build \
     Image qcom/sm8250-oculus-hollywood.dtb modules
```

## Command line

The release's command line is [`apk/cmdline.txt`](../apk/cmdline.txt):

```
rdinit=/init clk_ignore_unused pd_ignore_unused regulator_ignore_unused printk.devkmsg=on panic=10
log_buf_len=4M msm.separate_gpu_kms=1 watchdog.open_timeout=90 quest2_syncboss.oqvr_hmd_identity_dma=1
quest2_warm_reset.oqvr_boot_on_panic=1 quest2_warm_reset.oqvr_boot_stall_secs=60
driver_async_probe=qcom_scm,arm-smmu consoleblank=0 deferred_probe_timeout=600
sysctl.kernel.sched_util_clamp_min_rt_default=0 firmware_class.path=/lib/modules/<release>/firmware
oqvr_sleep_mode=on quest2_syncboss.oqvr_ctrl_haptics=1
```

`oqvr_sleep_mode` is read by the init, not the kernel ([docs/initramfs.md](../docs/initramfs.md)). The loader adds
the initramfs location and its own reservations.

## Module parameters

| Parameter | Set to | Why |
|---|---|---|
| `msm oqvr_disp_defer_video_en` | `1` | Turns the DSI video engine on at the display interface start, after the panel's on commands, as the vendor driver does. Off by default. |
| `msm separate_gpu_kms` | `1` | The GPU is its own DRM device, so the display binds without it. |
| `msm enable_preemption`, `oqvr_gpu_preempt_level` | `1`, `0` | GPU preemption on the A650 with four rings, switching at ringbuffer level. Off by default (one ring). |
| `panel-oculus-hollywood-sharp oqvr_panel_initial_level` | `800`-`1200` | Backlight level at probe. `0` (default) leaves it dark. |
| `panel-oculus-hollywood-sharp oqvr_panel_read_power_mode` | unset | `1` logs the panel's DCS power mode once after the on commands. |
| `quest2_syncboss.oqvr_hmd_identity_dma` | `1` | syncboss0 refuses to open if frames would use SE DMA and this is not set. |
| `quest2_syncboss.oqvr_ctrl_haptics` | `1` | Allows the controller haptic write, under a drive time cap per controller. Off by default. |
| `quest2_warm_reset.oqvr_boot_on_panic`, `oqvr_boot_stall_secs` | `1`, `60` | Warm reset back to Android on panic. Panic if boot stalls. |
| `hci_qca query_only` | unset | `1` makes the QCA6390 setup read the SoC version and power it down again, with no download. Needs `quest2-bt.config`. |

The GPU uses the `oculus,zap-preloaded` device tree property. The older `oqvr_gpu_zap_preloaded` parameter of
patch 10 is not needed.

## Licence

The patches are licensed under GPL-2.0, like the Linux kernel ([LICENSE](LICENSE)). New files carry their own SPDX
identifiers. The device tree and bindings use the usual upstream ones (`BSD-3-Clause`,
`GPL-2.0-only OR BSD-2-Clause`). The rest of the repository is GPL-3.0-or-later, see the
[top-level README](../README.md#licence).
