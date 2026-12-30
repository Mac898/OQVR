# GPU (Adreno 650)

**Works** with Mesa Turnip ([userspace/turnip/](../../userspace/turnip/README.md)): an off-screen test rendered 1920x3664
frames at over 300 per second. (observed) Let Android boot completely before the jump to Linux, because the GPU needs the
zap shader Android loads.

## Hardware

| Item | Value |
|---|---|
| Chip | Adreno 650, chip id 0x06050002 (A650v2) |
| GPU, GMU | `3d00000`, `3d6a000`; clocks `gpucc@3d90000` |
| SMMU | its own, `3da0000`; the stock driver works |
| Clocks | 305, 400, 441.6, 490, 525, 587, 670 MHz. The fused speed bin sets the top: 587 (bin 0), 670 (1, 2) or 525 (3). The tested unit offers 305 to 587 (observed) |
| Memory bandwidth | a value per clock from the downstream LPDDR4X table, in the DTS and voted by the GMU |

The nodes in mainline's `sm8250.dtsi` match downstream; the board DTS enables them.

## Firmware

The kernel asks for `qcom/a650_sqe.fw` and `qcom/a650_gmu.bin` in `/lib/firmware`. The app copies the headset's own files
there at each launch. The GMU firmware on the headset is identical to `linux-firmware`'s 2.1.8. (observed)

**The zap shader** takes the GPU out of secure mode. Android loads it at boot, and the secure world refuses a second load,
which would leave the GPU unusable. The DTS property `oculus,zap-preloaded` therefore makes the driver use the copy that
is already loaded. It never writes the secure-mode register itself. What happens if Android has not loaded it is
unknown.

## What the kernel patches handle

- The GPU's power sequencer is asleep when Linux starts, and must be woken before the GMU's first vote (`0046`).
- One bus address in the driver's table is different on this SM8250, so the table is looked up by name (`0049`).
- **Preemption** (`0081` to `0092`): the compositor can interrupt an application's work instead of waiting for it. The
  kernel's default is off; the release loads `msm` with `enable_preemption=1 oqvr_gpu_preempt_level=1`, where level 1 also
  switches in the middle of a submit. No GPU fault has been seen with it on. (observed)
- `separate_gpu_kms=1` makes the GPU a DRM device of its own, so that the display works without it.

Two options are off by default. With `oqvr_gpu_llc=1`, the system cache, the GPU did not start in its only run; later
fixes have not been tried. `oqvr_gpu_2m_pages=1` runs without a fault and showed no gain in one test. (observed)

Three more, as downstream has them, are off by default and have not run on a headset: the current limit (`oqvr_gpu_lm=1`),
adaptive clocking (`oqvr_gpu_acd=1`) and power collapse between frames (`oqvr_gpu_ifpc=1`).

The kernel takes the top clock when the GPU is busy more than half of the time and leaves it below 40 %. A Steam Link
stream keeps it busy 51 % at 587 MHz, so it stays there. (observed) With `oqvr_gpu_frame_clock=1` the compositor reports its
deadline and its late pictures, and the clock is the lowest that ends each frame in time. Off by default, not run on a
headset yet.

## Thermal

The clock goes down from 95 C, as downstream; 115 C is critical ([limits](cpufreq-thermal.md#temperature-limits)). In a
full-rate render with the fan at its lowest level the hottest zone rose to 55 C in about a minute. (observed)
