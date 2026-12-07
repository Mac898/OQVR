# GPU: Adreno 650 (A650v2) and GMU

**Works.** With the `msm` and `gpucc-sm8250` modules loaded, the GPU comes up on the first open of
`/dev/dri/renderD128`, runs command streams, and renders through Mesa Turnip (`userspace/turnip`). In an off-screen
test it rendered 1920x3664 frames at over 300 per second. (observed) It needs the SQE and GMU firmware from
`linux-firmware` or your headset. It also needs the zap shader Android loads, so Android must have booted
completely before the jump to Linux. Booting Linux directly from a cold start is untested.

## Hardware

| Item | Value |
|---|---|
| Chip | Adreno 650, chip id 0x06050002 (A650v2) |
| GPU registers | `kgsl_3d0_reg_memory` 0x3d00000 (0x40000), IRQ SPI 300 |
| GMU | `gmu@3d6a000` (0x30000), PDC at 0xb290000 and 0xb490000, RSC at 0x3de0000. IRQs SPI 304 (HFI) and 305 (GMU) |
| Clock controller | `gpucc@3d90000` (`qcom,sm8250-gpucc`), with the GPU CX and GX GDSCs. The GMU controls GX |
| GPU SMMU | `adreno_smmu@3da0000`, separate from the apps SMMU. It serves the GPU and GMU contexts, probes with the stock driver and needs no inherit mode |
| Memory | `gpu_mem`, a small no-map reserved region (8 KiB), the zap shader's destination |
| OPP table | 305, 400, 441.6, 490, 525, 587, 670 MHz in `sm8250.dtsi`. The top frequency depends on the fused speed bin: bin 0 caps at 587, bins 1 and 2 at 670, bin 3 at 525. This unit offers 305 to 587 MHz (observed) |
| Speed bin | Read from qfprom (`qfprom@784000`, cell at +0x19b). The project DTS enables the qfprom node read-only for this, and the config builds no nvmem sysfs file for it |
| DDR bandwidth | The project DTS gives each GPU OPP an `opp-peak-kBps`, from the downstream LPDDR4X GPU bus table: 1761718 at 305 MHz, 3972656 at 400, 6074218 at 441.6 to 525, 8171875 at 587 and 670. The GMU votes it per OPP (`kernel/patches/0078-*`) |

Mainline `sm8250.dtsi` describes all of these nodes with the same OPP levels as downstream, and the board DTS
enables them. The downstream kernel drove this GPU with KGSL (`/dev/kgsl-3d0`). Mainline uses msm DRM with Mesa
Freedreno and Turnip.

## Firmware

| File | Name the kernel asks for | Source |
|---|---|---|
| SQE microcode | `qcom/a650_sqe.fw` | `linux-firmware`, or your headset's copy |
| GMU firmware | `qcom/a650_gmu.bin` | `linux-firmware`, or your headset's copy |

- The GMU firmware on the headset is identical to `linux-firmware`'s (version 2.1.8). (observed) This repository
  contains no firmware.
- The firmware loader runs in the kernel's init namespace, so the files must be in `/lib/firmware` of the RAM root
  or in the path set with `firmware_class.path`. The app copies the headset's own files there from Android at each
  launch (the `files` stage in [../initramfs.md](../initramfs.md)). For development without the app the initramfs
  builder can carry them instead (`--firmware-dir`).

### Zap shader

The zap shader takes the GPU out of secure mode. It is signed for the device and loaded through the secure world.
Android loads it at boot and never unloads it, and the secure world refuses a second load: PAS init for the zap
shader fails with `-EINVAL`, and the GPU cannot be used.

The DTS therefore sets `oculus,zap-preloaded` on the `zap-shader` node (`kernel/patches/0047-*`, `0048-*`). The
driver then makes no firmware request, no SCM call and no write to the zap region. It leaves secure mode with
`CP_SET_SECURE_MODE` through the copy Android loaded. The module parameter `oqvr_gpu_zap_preloaded` (`0010-*`)
does the same without the DT property.

The DTS still names `a650_zap.mbn` in `firmware-name`. That marks the GPU as one that needs a zap shader, so after
a failed authentication the driver keeps requiring it (`0045-*`). It never falls back to writing the secure-mode
register itself, which the secure world blocks.

## Bring-up the kernel handles

- GPU RSC. Android's driver puts the GPU RSC to sleep when the GPU idles. Linux starts with it asleep
  (`RSC_STATUS0_DRV0` bit 16), so the GMU boots but its first bandwidth vote times out. The a6xx driver checks
  the RSC and runs the wake sequence when it reads asleep (`0046-*`).
- Bandwidth BCMs. The A650 table's BCM addresses are hard-coded. On this SM8250 the cmd-db has the CNOC BCM at
  0x50074, not 0x500a4, so the table is looked up by name. It fails with `-ENOENT` if a name is missing
  (`0049-*`).
- Power domains. CX, MX, EBI and GFX keep Android's votes ([power-thermal.md](power-thermal.md)).

## Preemption

The kernel default (`msm.enable_preemption=-1`) leaves one ring and no preemption, because the A650 catalogue entry
has no preemption quirk. The init loads `msm` with `enable_preemption=1 oqvr_gpu_preempt_level=0`
(`initramfs/bringup.plan`). The A650 then runs four ringbuffers and the command processor switches between them.
A compositor job on a high-priority ring no longer waits for a client job running on another ring.

- The submit path emits the preemption sequences: pseudo-register save addresses, preemption markers around the
  IBs, `CP_CONTEXT_SWITCH_YIELD`. The CP software interrupt is unmasked, and the GMU keepalive bit is held around
  a trigger. Each submit queue gets a user context record.
- The record size (2240 KiB) and the power-up register list are in the A650 catalogue entry. Code:
  `drivers/gpu/drm/msm/adreno/a6xx_catalog.c`, `a6xx_gpu.c`, `a6xx_preempt.c` (`kernel/patches/0081-*` to
  `0092-*`). Downstream uses the same scheme and registers (`oculus-linux-kernel:
  drivers/gpu/msm/adreno_a6xx_preempt.c`).
- `oqvr_gpu_preempt_level` 0 switches rings only between submits. Level 1 also switches at draw or bin
  boundaries. Both run stably. (observed)
- A failed switch away from an idle ring resets the GPU.
- Mesa Turnip enables its side when the kernel accepts `MSM_SUBMITQUEUE_ALLOW_PREEMPT`.
- Submit queue priorities map onto the DRM scheduler in order, so a lower priority value is served first
  (`0079-*`).

No GPU fault, hangcheck or recovery line appears in the kernel log with preemption on. (observed)

## Separate DRM devices

`separate_gpu_kms=1` registers the GPU as its own render-only DRM device, so the display binds without it. In the
project's kernel `DRM_MSM` is a module with the display pipeline (DPU, DSI) compiled into it, `SM_GPUCC_8250` is a
module and `ARM_SMMU` is built in, so the GPU is only touched when the modules are loaded. A small SCM patch keeps
the SCM probe from writing the secure-download-mode setting (`0006-*`, see [../booting.md](../booting.md)). A
bounded first-open test is `userspace/oqvr-gpu`.

## Thermal

Upstream `sm8250.dtsi` gives the GPU zones passive 85 C, hot 90 C and critical 110 C trips. Downstream used 95 C
passive for the GPU max-step zone. The GPU sensors count towards the fan's temperature ([fan.md](fan.md)). In a
full-rate off-screen render the hottest GPU zone rose to 55 C in about a minute with the fan at its lowest level.
(observed)

## Not known

- What happens when Android has not loaded a zap shader before the jump.
- The GPU speed bin of other units.
