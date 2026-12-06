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

## The main series

| # | Patch | What it does |
|---|---|---|
| 01 | dt-bindings: arm: qcom: Add Oculus Quest 2 (hollywood) | `oculus` vendor prefix and the board compatible. |
| 02 | dt-bindings: misc: Add Oculus Quest 2 syncboss MCU | Binding for the sensor-hub MCU on SPI (no programming interface). |
| 03 | dt-bindings: iommu: arm,smmu: Add Oculus Quest 2 apps SMMU inherit mode | Inherit-mode compatible and the three lists of entries a master may take over. |
| 04 | dt-bindings: power: reset: Add Oculus Quest 2 warm reset | Binding for the PS_HOLD warm reset node. |
| 05 | spmi: pmic-arb: Optionally mask PMIC interrupts inherited across kexec | Stops PMIC interrupts Android left enabled from storming before their drivers probe. |
| 06 | firmware: qcom_scm: Make no SCM calls the device firmware does not expect | No download-mode write without `qcom,dload-mode`, WAITQ only if available, QTEE probe only with `QCOMTEE`. |
| 07 | soc: qcom: geni-se: Allow a node without the DDR path | Lets an SE vote only its register paths. |
| 08 | spi: spi-geni-qcom: Keep the SE interrupt off while runtime suspended | No SE register access with the clocks off. |
| 09 | usb: dwc3: qcom-legacy: Quiesce the controller on shutdown | Stops dwc3 DMA into the old kernel's memory across kexec. |
| 10 | drm/msm/a6xx: Add oqvr_gpu_zap_preloaded module parameter | Optionally reuse a zap shader the secure world already holds. |
| 11 | iommu/arm-smmu: Add inherit mode for an SMMU left live across kexec | Binds the live apps SMMU without resetting it; allowlisted masters take over their inherited entries, masked ones included. |
| 12 | iommu/arm-smmu: inherit mode: Take over listed entries only at driver bind | Camera entries stay as Android left them until CAMSS binds. |
| 13 | misc: Add Oculus Quest 2 syncboss SPI link driver | `/dev/syncboss*`: IMU stream; checked IMU, camera, proximity and controller-link commands only; MCU clock offset from the panel TE; no MCU programming path. |
| 14 | misc: quest2-syncboss: Allow the controller haptic write behind a switch | Controller vibration with `quest2_syncboss.oqvr_ctrl_haptics=1`, under a drive time cap per controller. |
| 15 | misc: Add Oculus Quest 2 warm reset driver | Warm reset back to Android, optional on panic, and an optional boot-stall detector. |
| 16 | wifi: ath11k: Suspend hardware before firmware mode off for QCA6390 | Clean ath11k removal on QCA6390. |
| 17 | PCI/pwrctrl: Let the host bridge park and restore the link around power changes | Host callbacks around pwrctrl power-off and power-on. |
| 18 | PCI: qcom: Park the link before endpoint power-off and train it after power-on | Wi-Fi can be powered off and on again without losing the link. |
| 19 | dt-bindings: power: qcom,rpmpd: Add oculus,keep-unvoted-domains | Binding for 20. |
| 20 | pmdomain: qcom: rpmhpd: Optionally keep the votes of domains never voted for | Keeps Android's CX/MX/EBI/GFX votes at sync_state. |
| 21 | dt-bindings: regulator: Add Qualcomm PM8150L LCDB | Binding for 22. |
| 22 | regulator: Add switch-only driver for the Qualcomm PM8150L LCDB | Switches the panel bias rails; never sets a voltage. |
| 23 | drm/msm/dsi: Support more than one DSC slice per packet | Two DSC slices per packet, as the panel needs. |
| 24 | drm/msm/dsi: Let the panel supply the DSC rate-control ranges | The panel's own RC ranges. |
| 25 | drm/msm/dpu: Check the mode against the core clock it will run at | Accepts the panel's 120 Hz mode. |
| 26 | dt-bindings: display: panel: Add Oculus Quest 2 Sharp DSC panel | Binding for 27. |
| 27 | drm/panel: Add Oculus Quest 2 Sharp DSC panel | Panel power sequence, on/off commands, PPS and backlight. |
| 28 | drm/msm/dsi/phy: Keep the PHY resumed while its PLL clocks are unregistered | Fixes a deadlock on msm unload. |
| 29 | drm/msm/dsi: Do not pin the command buffer again for every transfer | Fixes a pin leak. |
| 30 | drm/msm/dsi: Set the timing double-buffer mode, HS timer and timing flush on SM8250 | DSI timing registers as the vendor driver sets them. |
| 31 | drm/msm/dsi/phy: Resync the 7nm PHY FIFO after the link clocks are on | PHY FIFO restarted with its clocks running. |
| 32 | drm/msm/dsi: Set the HS timer again after the controller soft reset | |
| 33 | drm/msm/dpu: Start only the master interface timing engine in split video mode on DPU 6 | Bonded video as the vendor driver runs it. |
| 34 | drm/msm/dpu: Use the split flush for split video mode on DPU 6 | |
| 35 | drm/msm/dsi: Send reads on their own link in synchronized bonded mode | Panel reads on bonded DSI. |
| 36 | drm/msm/dpu: Clean up the self-refresh helper with the CRTC | Fixes a use-after-free on unbind. |
| 37 | drm/msm/dpu: Delay a whole-porch programmable fetch by a line on SM8250 | Fixes the DSI FIFO underflow with the panel's short front porch. |
| 38 | drm/msm/dpu: Count the pending frame before the encoder kickoff | Clean disable in video mode. |
| 39 | drm/msm/dpu: Do not leave the frame done timer armed for a done frame | |
| 40 | drm/msm/dsi/phy: Program the 7nm PLL bias mux at PHY enable | The panel shows the video stream. |
| 41 | drm/msm/dsi: Optionally enable the video engine at the interface start | `msm.oqvr_disp_defer_video_en`, see below. |
| 42 | drm/msm/dsi: Keep the PHY resumed while the display snapshot reads it | |
| 43 | drm/msm/dsi: Leave the error interrupt masked after an error flood | |
| 44 | drm/msm: Unpin the fbdev buffer when the fbdev goes away | Fixes a pin leak on unbind. |
| 45 | drm/msm/adreno: Keep a signed zap shader required after an unsupported auth | Never falls back to a register write the secure world blocks. |
| 46 | drm/msm/a6xx: Wake a GPU RSC left asleep by a previous owner | The GMU starts after Android. |
| 47 | dt-bindings: display/msm/gpu: Add oculus,zap-preloaded | Binding for 48. |
| 48 | drm/msm/adreno: Use a zap shader the previous OS left loaded | The GPU leaves secure mode through Android's zap shader. |
| 49 | drm/msm/a6xx: Look up the A650 bandwidth table BCMs in cmd-db | Correct CNOC vote on this SM8250. |
| 50 | dt-bindings: iio: magnetometer: Add ams AS5510 | Binding for 51. |
| 51 | iio: magnetometer: Add ams AS5510 linear Hall sensor driver | IPD slider position. |
| 52 | media: i2c: ov7251: Make the enable GPIO optional | |
| 53 | dt-bindings: media: i2c: ovti,ov7251: Add ovti,mcu-controlled | Binding for 54. |
| 54 | media: i2c: ov7251: Support sensors programmed by a companion MCU | No I2C access to the tracking cameras; the MCU programs them. |
| 55 | clk: qcom: camcc-sm8250: Bring the camera config path up before the first camcc access | camcc probes on a camera subsystem the boot firmware left idle. |
| 56 | misc: Add Oculus Quest 2 charger status and keepalive driver | Read-only charger status; optional capped-current charging keepalive, waits for the battery gauge; stops above 52 C and resumes at 50 C. |
| 57 | scsi: ufs: core: Add a read-only mode that never writes to the device | `SCSI_UFSHCD_READ_ONLY`. |
| 58 | dm ioctl: Let built-in code create a device after boot | For 59. |
| 59 | misc: Add Oculus Quest 2 userdata handoff consumer | Read-only dm devices for files the loader hands over. |
| 60 | dt-bindings: cpu: idle-states: Add linux,default-off | Binding for 61. |
| 61 | cpuidle: dt: Allow an idle state to start disabled | Idle states registered but off until user space enables them. |
| 62 | dt-bindings: input: qcom,pm8941-pwrkey: Add qcom,keep-ps-hold-reset-type | Binding for 63. |
| 63 | Input: pm8941-pwrkey: Optionally leave the PS_HOLD reset type alone | The keys never touch the reset type the warm reset relies on. |
| 64 | dt-bindings: soc: qcom: smp2p: Add oculus,inherit-pas-shutdown | Binding for 65. |
| 65 | soc: qcom: smp2p: Shut down a remote processor the previous OS left running | The ADSP Android left running is stopped before its smp2p item is reset. |
| 66 | spi: spi-geni-qcom: Count unexpected IRQ status instead of logging it | No warning on every SE DMA transfer. |
| 67 | clk: qcom: videocc-sm8250: Connect the video config ports before the first videocc access | videocc probes on a video subsystem the boot firmware left idle. |
| 68 | media: venus: Shut down a resident image and retry once when the start fails | The codec firmware starts after Android. |
| 69 | media: venus: Scale IRIS2 through the codec clock's OPPs | The codec clock leaves its lowest OPP. |
| 70 | media: venus: Divide the session load by the work route in decide_core() | Admits what the four VPP pipes decode. |
| 71 | media: venus: Refuse sessions above the core's max_load in decide_core() | |
| 72 | dt-bindings: sound: asahi-kasei,ak4375: Add the AK4331 | Binding for 73. |
| 73 | ASoC: codecs: ak4375: Add the AK4331 | Headphone DAC. |
| 74 | dt-bindings: vendor-prefixes: Add C-Media Electronics | |
| 75 | dt-bindings: sound: Add the C-Media CM7104 DSP codec | Binding for 76. |
| 76 | ASoC: codecs: Add the C-Media CM710x DSP codec | Speaker, microphones and the headphone feed. |
| 77 | ASoC: qcom: sm8250: Primary MI2S capture, several codecs, jack | The sound card for 73 and 76. |
| 78 | drm/msm/a6xx: Add the A650 bus scaling BCMs | DDR bandwidth votes per GPU OPP. |
| 79 | drm/msm: Map submitqueue priorities onto drm_sched in order | A realtime queue is scheduled first. |
| 80 | drm/msm: Keep DSI peripheral drivers loaded while userspace holds the device | Fixes a crash on panel module unload with the display open. |
| 81 | drm/msm: Add submitqueue setup and close hooks | For 88. |
| 82 | drm/msm/a6xx: Don't use an uninitialised ttbr in the preemption SMMU record | |
| 83 | drm/msm/a6xx: Make the preemption level selectable | `msm.oqvr_gpu_preempt_level`, see below. |
| 84 | drm/msm/a6xx: Add the A650 power-up register list for preemption | |
| 85 | drm/msm/a6xx: Use the A6xx GMU keepalive bit around a preemption trigger | |
| 86 | drm/msm/a6xx: Write bv_rptr_addr to the preemption record on A7xx only | |
| 87 | drm/msm/a6xx: Don't switch to a zero TTBR0 on A6xx preemption | |
| 88 | drm/msm/a6xx: Give each submitqueue a user context record for preemption | |
| 89 | drm/msm/a6xx: Emit the preemption sequences on A6xx | |
| 90 | drm/msm/a6xx: Set the A650 preemption record size | |
| 91 | drm/msm/a6xx: Enable preemption on A6xx targets that support it | `msm.enable_preemption=1` turns it on for the A650. |
| 92 | drm/msm: Reset the GPU after a failed preemption switch away from an idle ring | |
| 93 | dt-bindings: thermal: Add Oculus Quest 2 fan temperature | Binding for 94. |
| 94 | thermal: Add Oculus Quest 2 fan temperature sensor | The fan follows 5 s means of the die sensors. |
| 95 | arm64: dts: qcom: Add Oculus Quest 2 (hollywood) | The board device tree. |
| 96 | arm64: configs: Add Oculus Quest 2 config fragments | `quest2.config`, `quest2-iter.config`, `quest2-gpu.config`, `quest2-smmu.config`, `quest2-audio.config`. |
| 97 | arm64: configs: quest2: Pin the options defconfig sets differently | `defconfig` plus the fragments gives the tested configuration (no TV/SDR/DVB, extra sensors, SAS, dm-mirror/dm-zero; `/proc/scsi` on). |
| 98 | arm64: configs: quest2: Enable utilization clamping | `CONFIG_UCLAMP_TASK`, so a real-time thread no longer holds its CPU cluster at the top frequency. |
## The debug series

| # | Patch | Default |
|---|---|---|
| 01 | arm64: DIAGNOSTIC: Add Oculus Quest 2 watchdog-timing boot beacon | Off (`CONFIG_QUEST2_DIAG_WDT_BEACON`); adds about 84 s to every boot. |
| 02 | arm64: configs: Add Oculus Quest 2 diagnostic config fragment | `quest2-diag.config`: lockup and hung-task panics, dynamic debug. |
| 03 | drm/msm: DIAGNOSTIC: Oculus Quest 2 display diagnostics | Register logs at enable, first frames and errors on by default; every switch that changes programming off. |
| 04 | drm/panel: oculus-hollywood-sharp: DIAGNOSTIC: Panel state reads and wake switches | Off. |
| 05 | drm/msm/a6xx: DIAGNOSTIC: Oculus Quest 2 GMU and GPU diagnostics | Off, except one line when the GPU first comes up. |
| 06 | iommu/arm-smmu: DIAGNOSTIC: Oculus Quest 2 SMMU state dumps | Off (`arm_smmu.oqvr_smmu_adreno_dump=1`, `oqvr_smmu_late_dump`). |
| 07 | media: qcom: camss: DIAGNOSTIC: sm8250 status logs at stream off | On (reads and logs only). |
| 08 | clk: qcom: videocc-sm8250: DIAGNOSTIC: Read-only video clock path file | `oqvr_vdec_mvs0_state` sysfs file; reads registers only when it is read. |
| 09 | media: venus: DIAGNOSTIC: Log the codec clock state at each rate change | On (one log line per change of the requested codec clock). |

All of them only read hardware and log, except the switches in 03 and 04, which are off unless set.

The kernel tested on the device, and the one in the beta images, is `patches/` plus `patches-debug/`. The main
series alone has not run on the device. It lacks only what 03, 05, 07, 08 and 09 do by default: register reads,
a read-only sysfs file and log lines in the display, GPU, camera and video drivers, including a 25 ms register
read loop that 03 runs on a workqueue at the first frame.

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

| Part | State |
|---|---|
| USB 2.0 peripheral (gadget Ethernet) | Works |
| syncboss: IMU stream, tracking cameras, proximity sensor, controller link (no pairing) | Works |
| CPU frequency scaling, thermal zones, fan | Works |
| CPU idle (per-CPU states) | Works; registered disabled, user space enables them |
| Power and volume keys | Works |
| Battery gauge (read-only) | Works |
| Charging | Works with limits: capped at 0.5 A, keepalive only |
| Display (bonded DSI, 120 Hz, framebuffer console) | Works |
| GPU (Adreno 650) | Works |
| Wi-Fi (QCA6390) | Works |
| Tracking cameras (4x OV7251) | Works, with the display up (the MCU triggers on the display's TE) |
| IPD slider (AS5510) | Works |
| Internal storage (UFS) | Read-only |
| Audio: speaker, microphones, headphones (ADSP, CM7104, AK4331) | Works |
| Video decode (venus) | Works with limits: HEVC; H.264 output differs from the reference at 120 fps |
| Bluetooth | Not enabled |

## Licence

The patches are licensed under GPL-2.0, like the Linux kernel ([LICENSE](LICENSE)). New files carry their
own SPDX identifiers; the device tree and bindings use the usual upstream ones (`BSD-3-Clause`,
`GPL-2.0-only OR BSD-2-Clause`). The rest of the repository is GPL-3.0-or-later, see the
[top-level README](../README.md#licence).
