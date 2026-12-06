# GPU: Adreno 650 (A650v2) and GMU

**Works.** With the `msm` and `gpucc-sm8250` modules loaded, the GPU comes up on the first open of
`/dev/dri/renderD128`, runs command streams, and renders through Mesa Turnip (`userspace/turnip`). In an
off-screen test it rendered 1920x3664 frames at over 300 per second. (observed) It needs the SQE and GMU
firmware from `linux-firmware` or your device, and a zap shader that Android has already loaded: Android must
have booted completely before the jump to Linux. Booting Linux directly from a cold start is untested. GPU
preemption is opt-in (see Preemption below).

## Hardware

| Item | Value |
|---|---|
| Chip | Adreno 650, chip id 0x06050002 (A650v2) |
| GPU registers | `kgsl_3d0_reg_memory` 0x3d00000 (0x40000); IRQ SPI 300 |
| GMU | `gmu@3d6a000` (0x30000), PDC at 0xb290000 and 0xb490000, RSC at 0x3de0000; IRQs SPI 304 (HFI) and 305 (GMU) |
| Clock controller | `gpucc@3d90000` (`qcom,sm8250-gpucc`); GPU CX and GX GDSCs. GX is GMU-controlled |
| GPU SMMU | `adreno_smmu@3da0000`, **separate from the apps SMMU**; it serves the GPU and GMU contexts. It probes with the stock driver and needs no inherit mode |
| Memory | `gpu_mem`, a small no-map reserved region (8 KiB) that is the zap shader's destination; it is in the DTS `reserved-memory` |
| OPP table | 305, 400, 441.6, 490, 525, 587, 670 MHz in `sm8250.dtsi`. The top frequency depends on the fused speed bin (bin 0 caps at 587, bins 1/2 at 670, bin 3 at 525). This unit offers 305 to 587 MHz (observed) |
| Speed bin | read from qfprom (`qfprom@784000`, cell at +0x19b); the project DTS enables the qfprom node read-only for this, and the config builds no nvmem sysfs file for it |

The mainline `sm8250.dtsi` describes all of these nodes with the same OPP levels as downstream; the board DTS
enables them. The downstream kernel drove this GPU with KGSL (`/dev/kgsl-3d0`); mainline uses msm DRM plus Mesa
Freedreno/Turnip.

## Firmware

| File | Name the kernel asks for | Source |
|---|---|---|
| SQE microcode | `qcom/a650_sqe.fw` | `linux-firmware`, or your device's copy |
| GMU firmware | `qcom/a650_gmu.bin` | `linux-firmware`, or your device's copy |

- The GMU firmware on the device is identical to `linux-firmware`'s (version 2.1.8). (observed) This repository
  does not contain any firmware.
- The firmware loader runs in the kernel's init namespace, so the files must be in `/lib/firmware` of the RAM root
  or in the path set with `firmware_class.path`. The app copies the headset's own files there from Android at each
  launch (the `files` stage in [../initramfs.md](../initramfs.md)); for development without the app the initramfs
  builder can carry them instead (`--firmware-dir`).

### Zap shader

The zap shader takes the GPU out of secure mode. It is signed for the device and loaded through the secure
world. Android loads it at boot and never unloads it, and the secure world refuses a second load: the
authentication call fails with `-EINVAL`, and the GPU cannot be used. The DTS therefore sets
`oculus,zap-preloaded` on the `zap-shader` node (`kernel/patches/0046-*`, `0047-*`). The driver then makes no
firmware request, no SCM call and no write to the zap region, and leaves secure mode with
`CP_SET_SECURE_MODE` through the copy Android loaded. The DTS still names `a650_zap.mbn` in `firmware-name`,
which marks the device as one that needs a zap shader: the driver keeps requiring it after a failed
authentication instead of writing the secure-mode register itself, which the secure world blocks
(`0044-*`). The older `oqvr_gpu_zap_preloaded` module parameter (`0010-*`) does the same without the DT property.

## Bring-up details the kernel handles

- **GPU RSC.** Android's vendor driver puts the GPU RSC to sleep when the GPU idles. Linux starts with it asleep
  (`RSC_STATUS0_DRV0` bit 16), the GMU boots, and its first bandwidth vote times out. The a6xx driver now checks
  the RSC and runs the wake sequence when it reads asleep (`0045-*`).
- **Bandwidth BCMs.** The A650 table's BCM addresses are hard-coded. On this SM8250 the cmd-db has the CNOC BCM
  at 0x50074, not 0x500a4, so the table is looked up by name and fails with `-ENOENT` if a name is missing
  (`0048-*`).
- **Power domains.** CX, MX, EBI and GFX keep Android's votes ([power-thermal.md](power-thermal.md) section 2).

## Preemption

**Works, opt-in.** With `msm.enable_preemption=1 msm.oqvr_gpu_preempt_level=0` the A650 runs four ringbuffers and the
command processor switches between them. A compositor job on a high-priority ring then no longer waits for
a client job running on another ring. The default (`enable_preemption=-1`) leaves one ring and no
preemption, because the catalogue entry has no preemption quirk.

- The submit path emits the preemption sequences: pseudo-register save addresses, preemption markers
  around the IBs, `CP_CONTEXT_SWITCH_YIELD`. The CP software interrupt is unmasked and the GMU keepalive bit
  is held around a trigger. Each submit queue gets a user context record.
- The record size (2240 KiB) and the power-up register list are in the A650 catalogue entry. Code:
  `drivers/gpu/drm/msm/adreno/a6xx_catalog.c`, `a6xx_gpu.c`, `a6xx_preempt.c`. Downstream uses the same
  scheme and registers (`oculus-linux-kernel: drivers/gpu/msm/adreno_a6xx_preempt.c`).
- `oqvr_gpu_preempt_level` 0 switches rings only between submits. Level 1 also switches at draw or bin boundaries.
  Both run stably. The project loads level 0. (observed)
- A failed switch away from an idle ring resets the GPU.
- Mesa Turnip enables its side when the kernel accepts `MSM_SUBMITQUEUE_ALLOW_PREEMPT`.

No GPU fault, hangcheck or recovery line appears in the kernel log with preemption on. (observed)

## Separate DRM devices

`separate_gpu_kms=1` registers the GPU as its own render-only DRM device, so the display binds without it. In
the project's kernel `DRM_MSM` is a module with the display pipeline (DPU, DSI) compiled into it, `SM_GPUCC_8250` is a
module and `ARM_SMMU` is built in, so the GPU is only touched when the modules are loaded. The kernel also carries a
small SCM patch so that the SCM probe never writes the secure-download-mode setting (see
[../booting.md](../booting.md)). A bounded first-open test is `userspace/oqvr-gpu`.

## Thermal

Upstream `sm8250.dtsi` gives the GPU zones passive 85 C, hot 90 C and critical 110 C trips. Downstream used
95 C passive for the GPU max-step zone. The GPU sensors count towards the fan's temperature ([fan.md](fan.md)).
In a full-rate off-screen render the hottest GPU zone rose to 55 C in about a minute with the fan at its
lowest level. (observed)

## Not known

- What happens when Android has not loaded a zap shader before the jump.
- The GPU speed bin of other units.
