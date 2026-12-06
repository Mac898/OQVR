# Kernel

Mainline Linux for the Oculus Quest 2 (codename "hollywood", Qualcomm XR2 / SM8250), as a patch series on
top of Linux **v6.18.55** (linux-stable).

The kernel is started from the running Android system by the
[quest-kexec boot loader](https://github.com/Mac898/quest-kexec). It relies on the state Android, the
secure firmware and the remote processors leave behind, and leaves most of that hardware alone.

## Layout

| Path | Contents |
|---|---|
| `patches/` | The main series, `git format-patch` output, applied in the order of `patches/series`. |
| `patches-debug/` | Diagnostic series on top of the main one (`patches-debug/series`). |
| `build.sh` | Applies the series to v6.18.55, configures and builds `Image`, the DTB and the modules. |

## Patches

98 patches on v6.18.55 in `patches/` and a 9-patch diagnostic series in `patches-debug/`; what each one does is in
[PATCHES.md](PATCHES.md).

The kernel tested on the device, and the one in the beta images, is `patches/` plus `patches-debug/`. The main
series alone has not run on the device. It lacks only what debug patches 03, 05, 07, 08 and 09 do by default: register reads,
a read-only sysfs file and log lines in the display, GPU, camera and video drivers, including a 25 ms register
read loop that debug patch 03 runs on a workqueue at the first frame.

## Building

```sh
# clone linux-stable v6.18.55 (shallow), apply, build into ./out
./build.sh --fetch ~/src/linux-quest2 --out out

# or use an existing linux-stable checkout that has the v6.18.55 tag
./build.sh --src ~/src/linux-stable --out out --jobs 16
```

`--tarball DIR` downloads the release tarball instead of cloning. Options: `--debug` also applies
`patches-debug/` and adds `quest2-diag.config`; `--out DIR`; `--obj DIR` (the build tree, default `OUT/build`);
`--config FILE` (start from a complete `.config` with `olddefconfig` instead of the fragments, to rebuild a kernel
whose `.config` was kept); `--jobs N`; `--branch NAME`; `--no-apply`. The cross compiler defaults to
`aarch64-linux-gnu-`. For a byte-identical rebuild also set the `KBUILD_BUILD_TIMESTAMP`, `KBUILD_BUILD_VERSION`,
`KBUILD_BUILD_USER` and `KBUILD_BUILD_HOST` of the original build; give the timestamp in a form `date -d` parses
(for example with a numeric zone, `+1100`), or the built-in initramfs gets the wall-clock time.

`--debug` builds the tested kernel, the one in the beta images: its `.config` is the tested configuration. Without
`--debug` the `.config` differs from it only in the options of `quest2-diag.config` and those that follow them.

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

```
rdinit=/init clk_ignore_unused pd_ignore_unused regulator_ignore_unused printk.devkmsg=on panic=10
log_buf_len=4M msm.separate_gpu_kms=1 watchdog.open_timeout=90 quest2_syncboss.oqvr_hmd_identity_dma=1
quest2_warm_reset.oqvr_boot_on_panic=1 quest2_warm_reset.oqvr_boot_stall_secs=60 driver_async_probe=qcom_scm,arm-smmu
consoleblank=0 firmware_class.path=/lib/modules/<release>/firmware deferred_probe_timeout=600
```

The loader adds the initramfs location and its own reservations.

## Module parameters

| Parameter | Set to | Why |
|---|---|---|
| `msm oqvr_disp_defer_video_en` | `1` | Turns the DSI video engine on at the display interface start, after the panel's on commands, as the vendor driver does. Off by default. |
| `msm separate_gpu_kms` | `1` | The GPU is its own DRM device, so the display binds without it. |
| `msm enable_preemption`, `oqvr_gpu_preempt_level` | `1`, `0` | GPU preemption on the A650 with four rings, switching at ringbuffer level. Off by default (one ring). |
| `panel-oculus-hollywood-sharp oqvr_panel_initial_level` | `800`-`1200` | Backlight level at probe; `0` (default) leaves it dark. |
| `panel-oculus-hollywood-sharp oqvr_panel_read_power_mode` | unset | `1` logs the panel's DCS power mode once after the on commands. |
| `quest2_syncboss.oqvr_hmd_identity_dma` | `1` | syncboss0 refuses to open if frames would use SE DMA and this is not set. |
| `quest2_syncboss.oqvr_ctrl_haptics` | unset | `1` allows the controller haptic write, under a drive time cap per controller. Off by default. |
| `quest2_warm_reset.oqvr_boot_on_panic`, `oqvr_boot_stall_secs` | `1`, `60` | Warm reset back to Android on panic; panic if boot stalls. |

The GPU uses the `oculus,zap-preloaded` device tree property; the older `oqvr_gpu_zap_preloaded` parameter of patch 10
is not needed.

## Hardware support

See the support table in the [top-level README](../README.md#status).

## Licence

The patches are licensed under GPL-2.0, like the Linux kernel ([LICENSE](LICENSE)). New files carry their
own SPDX identifiers; the device tree and bindings use the usual upstream ones (`BSD-3-Clause`,
`GPL-2.0-only OR BSD-2-Clause`). The rest of the repository is GPL-3.0-or-later, see the
[top-level README](../README.md#licence).
