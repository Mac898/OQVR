# Video decoder (Venus, "kona-vidc")

**Works.** H.264 and HEVC decode through the `venus` V4L2 stateful driver, `/dev/video0`. The output matches
ffmpeg's decode of the same streams bit for bit, except as noted under Limit. A 3664x1920 stream decodes at 250
to 300 frames per second unpaced, and in 6 to 7 ms per frame when paced at the display rate. (observed,
`userspace/oqvr-vdec`) The decoder firmware comes from your own headset. None is shipped here.

Sources:
- Project DTS: `&venus`, `&videocc`.
- Our patches: `kernel/patches/0067-*` to `0071-*` (`drivers/clk/qcom/videocc-sm8250.c`,
  `drivers/media/platform/qcom/venus/`).
- Downstream (`oculus-linux-kernel`): `techpack/video/msm/vidc/msm_vidc_platform.c`,
  `arch/arm64/boot/dts/vendor/qcom/kona-vidc.dtsi`.

The modules are listed in `kernel/modules-allow.txt`.

## Hardware

| Item | Value |
|---|---|
| Node | `vidc@aa00000`, IRIS2 / VPU 2, 4 VPP pipes. Mainline matches `qcom,sm8250-venus` with the `venus` driver |
| Clocks and power | `gcc_video_axi0`, videocc core and vcodec clocks, `mvs0` and `mvs0c` GDSCs. Operating points 240 / 338 / 366 / 444 MHz |
| Firmware | `qcom/sm8250/oculus/hollywood/venus.mdt` from your headset, loaded into a 5 MiB reserved region at 0x86e00000 |
| Decode | H.264, HEVC, VP8, VP9, MPEG-2. Up to 8192x8192, 138,240 macroblocks per frame, up to 960 fps, 220 Mb/s. UBWC output (downstream capability table) |
| Encode | H.264, HEVC, VP8 (downstream table). Not used |

Only the non-secure stream is mapped. The DTS takes over its apps SMMU entry when `venus` binds
([smmu.md](smmu.md)). The secure video contexts and content protection are not used.

## What the kernel does

- videocc (`0067-*`). The video subsystem is idle when Linux starts, and an access to videocc in that state ends
  in an asynchronous SError, as the camera clock controller does ([cameras.md](cameras.md)). So the probe first
  votes the CPU-to-video-config path and connects the config NoC's video ports. Unbind undoes both.
- Firmware start (`0068-*`). If the image fails to load or start, the driver shuts down any image left running and
  retries once.
- Clock scaling (`0069-*`, `0070-*`). On IRIS2, `venus` looks up the operating points on `vcodec0_core`. The
  `core` clock has a different divider, and every request above the lowest point failed on it. The load is
  counted per VPP pipe, because the decoder spreads over all four. A 1080p60 stream stays at 240 MHz. A 3664x1920
  stream runs the codec clock at 444 MHz. (observed)
- Admission (`0071-*`). A session is refused when it and the started sessions together exceed the core's
  macroblock rate, 7833600 macroblocks per second on SM8250. That admits one 3664x1920 stream at 120 fps, or two
  1856x1920 streams at up to 281 fps each.

## Observed

| Stream | Unpaced | Paced at its rate (latency p50 / p99) |
|---|---|---|
| H.264 1920x1080 | 329 fps | 60.6 fps (5.3 / 9.0 ms) |
| H.264 3664x1920 | 250 fps | 73.3 fps (7.3 / 9.1 ms) |
| HEVC 3664x1920 | 305 fps | 73.3 fps (6.0 / 11.3 ms) |

Frames are exported as DMA-bufs (`VIDIOC_EXPBUF`) for Vulkan import. The rates were measured without checksumming
the output.

Limit: the H.264 120 fps test streams do not match their reference checksums. The HEVC versions of the same
streams do. (observed)

## Not known

- Encode.
- Whether the `iris` driver works here. It also supports SM8250, but only `venus` was tested.
