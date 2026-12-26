# Video decoder (Venus)

**Works.** H.264 and HEVC decode through the `venus` V4L2 driver on `/dev/video0`. The pictures match ffmpeg's bit for bit,
except for the H.264 test streams at 120 fps; HEVC versions of the same streams match. (observed)

| Item | Value |
|---|---|
| Node | `vidc@aa00000`, IRIS2 / VPU 2, `qcom,sm8250-venus` |
| Clock steps | 240, 338, 366, 444 MHz |
| Formats | H.264, HEVC, VP8, VP9, MPEG-2; 10-bit for HEVC and VP9. Encoding is not used |
| Load limit | 7833600 macroblocks per second: one 3664x1920 stream at 120 fps, or two 1856x1920 streams at up to 281 fps each |
| Firmware | `qcom/sm8250/oculus/hollywood/venus.mdt` from the headset, signed for the device; the repository ships none |

Only the non-secure stream is mapped ([smmu.md](smmu.md)). Content protection is not used.

| Stream | As fast as it goes | At its own rate: median / 99 % latency |
|---|---|---|
| H.264 1920x1080 | 329 fps | 5.3 / 9.0 ms at 60.6 fps |
| H.264 3664x1920 | 250 fps | 7.3 / 9.1 ms at 73.3 fps |
| HEVC 3664x1920 | 305 fps | 6.0 / 11.3 ms at 73.3 fps |

(observed, with [oqvr-vdec](../../userspace/oqvr-vdec/README.md))

## For a porter

- Loading the video clock driver on an idle block ends in a bus error. The patch votes the block's bus path first
  (`0067`); the cameras need the same.
- Clock scaling needs patches `0069` and `0070`: mainline looks up the steps on the wrong clock, and every request above the
  lowest failed. Tell the driver the frame rate, or the clock may stay too low.
- The firmware's memory is never dumped after a crash, because reading memory the secure world owns could reset the SoC
  (`0199`).
- The `iris` driver also supports SM8250, but has not been tried.
