# kernel/

Mainline Linux v6.18.55 for the Quest 2 (codename "hollywood", Snapdragon XR2 / SM8250), as a patch series. The
[kexec loader](../loader/README.md) starts it from the running Android system, so it takes over hardware that Android,
the secure firmware and the remote processors have already set up, and leaves most of that alone. What works is in the
[top-level README](../README.md#status); how the hardware behaves is in the
[hardware reference](../docs/hardware/README.md).

| Path | Contents |
|---|---|
| `patches/` | the series: 288 patches, in the order of `patches/series` |
| [PATCHES.md](PATCHES.md) | one line per patch |
| `patches-debug/` | 9 diagnostic patches on top: extra log lines and register reads. The two `fault-*` files are for tests and in no series |
| `patches-release/` | the tail for a kernel without diagnostics: 2 patches, and 2 of the diagnostic ones |
| `config-required.txt`, `check-config.sh` | the options without which the headset can be damaged or its storage written. Both builds stop when one is missing |
| `build.sh` | builds the kernel alone |
| [cold/](cold/README.md) | for a start from an unlocked boot loader, not run yet: command line and boot image |

**The tested kernel, also the one in the beta images, is `patches/` with `patches-debug/`.** The kernel with
`patches-release/` has not run on a headset.

## What the patches do

[PATCHES.md](PATCHES.md) lists every patch, and each one's message explains it. By area:

- **Living with Android's leftovers.** The SMMU, power domains, PMIC interrupts, remote processors and secure firmware
  keep their state instead of being reset.
- **The board**: device tree, bindings and the `quest2*.config` fragments.
- **Display**: the panel, its DSC and dual DSI link, 120, 90 and 72 Hz.
- **GPU**: preemption, bus scaling, the firmware Android left behind; off by default, the system cache, current limit,
  adaptive clock and power collapse between frames.
- **Sensor hub, cameras and the lens slider.**
- **Storage**: a UFS driver that can only read, and the write allowlist for the app's volume.
- **Battery and charging**: a capped charger driver with its limits.
- **Heat**: the vendor kernel's clock limits and critical temperature.
- **Wi-Fi and Bluetooth**: clean power cycling, and a filter on the vendor commands Bluetooth may send.
- **Video decoder, audio codecs, fan sensor, suspend.**
- **The warm return to Android.**
- **A start from the boot loader** (not run yet): two more device trees, and what they need from the watchdog, SMMU, panel
  and storage drivers.

## Building

The release kernel comes from the Yocto build ([docs/building.md](../docs/building.md)). `build.sh` builds the kernel
alone, for work on it:

```sh
kernel/build.sh --fetch ~/src/linux-quest2 --debug --out out         # clones linux-stable v6.18.55 first
kernel/build.sh --src ~/src/linux-stable --debug --out out --jobs 16  # a clean checkout that has the tag
```

- `--debug` takes the diagnostic series: the tested kernel. Without it you get the release tail. In the Yocto build the switch
  is `OQVR_KERNEL_DEBUG` (default `"1"`, the diagnostic series), set in a layer of your own.
- `--no-apply` builds the tree as it is, once it carries the series.
- `--config FILE` starts from a complete `.config` instead of the fragments.
- `CROSS_COMPILE` sets another compiler prefix than `aarch64-linux-gnu-`, and `LLVM=1` builds with clang.

Its result is `Image`, the device tree blob and the modules. The configuration is arm64's `defconfig` with the series'
`quest2*.config` fragments. `git am kernel/patches/*.patch` on v6.18.55 gives a tree to work in.

## Module parameters

The release's command line is [apk/cmdline.txt](../apk/cmdline.txt), and the parameters of its modules are in
[initramfs/bringup.plan](../initramfs/bringup.plan). The project's own parameters start with `oqvr_`; `modinfo` describes
them. The ones that matter when you boot your own kernel:

| Parameter | Release | Why |
|---|---|---|
| `clk_ignore_unused`, `pd_ignore_unused`, `regulator_ignore_unused` | set | keeps on what Android left on |
| `msm.separate_gpu_kms` | 1 | display and GPU are separate devices |
| `msm.oqvr_disp_defer_video_en` | 1 | video starts only after the panel's on commands |
| `msm.enable_preemption`, `msm.oqvr_gpu_preempt_level` | 1, 1 | the compositor can interrupt an application on the GPU |
| `quest2_syncboss.oqvr_hmd_identity_dma` | 1 | the sensor hub's device refuses to open without it |
| `quest2_syncboss.oqvr_ctrl_haptics` | 1 | controller vibration, with a cap on the drive time |
| `quest2_warm_reset.oqvr_boot_on_panic` | 1 | a kernel panic returns to Android and keeps the log |
| `btqca.fw_sha256` | the headset's own files | Bluetooth firmware is sent only if its sha256 is listed |

## Licence

The patches are licensed under GPL-2.0, like the Linux kernel ([LICENSE](LICENSE)). New files carry their own SPDX
identifiers. The device tree and bindings use the usual upstream ones (`BSD-3-Clause`,
`GPL-2.0-only OR BSD-2-Clause`). The rest of the repository is GPL-3.0-or-later, see the
[top-level README](../README.md#licence).
