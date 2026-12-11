# oqvr-vdec

A decode test for the Venus video decoder. Static aarch64; it opens only the V4L2 video node. It feeds an H.264 or
HEVC Annex-B file through the stateful memory-to-memory decoder and reports frames, throughput, per-frame latency
and, with `--md5`, an MD5 of the visible NV12 output.

    oqvr-vdec [options] FILE
    oqvr-vdec --list [-d DEV]
    oqvr-vdec --selftest

| Option | Effect |
|---|---|
| `-d DEV` | Decoder node. Default: the first M2M decoder that takes the codec |
| `-c h264\|hevc` | Codec. Default: from the file name (`.265`, `.h265` or `.hevc` is HEVC, anything else H.264) |
| `-W W -H H` | Coded size hint for the OUTPUT format (default 1920x1080) |
| `--fps F` | Feed F access units per second, and report the latency from each unit's due time. Default: as fast as the decoder takes them |
| `--rate R` | Tell the decoder the stream's frame rate (`VIDIOC_S_PARM`, 1..240). Default: not set |
| `--loops N` | Feed the file N times (1..100) |
| `--frames N` | Stop after N access units |
| `--seconds S` | Stop after S seconds (1..600, default 60) |
| `--level L` | Write level L (1.0..6.2) into every SPS (and VPS for HEVC) of a private copy before feeding |
| `--md5` | MD5 of the visible NV12 pictures, Y rows then UV rows |
| `--expbuf` | Export each capture buffer once as a DMA-buf and report it |
| `--count` | Only split the file into access units and print the count; opens no device |

## Build

    KSRC=<linux 6.18 tree> userspace/oqvr-vdec/build.sh          # OUT/oqvr-vdec, OUT/SHA256SUMS
    KSRC=<linux 6.18 tree> userspace/oqvr-vdec/build.sh bundle   # also OUT/oqvr-vdec.tar

`KSRC` gives the uapi headers (the `kernel/build.sh` tree works). `OUT` and `CROSS` work as for the other recipes
([userspace/README.md](../README.md#building)). With `qemu-aarch64` on the host the build runs `--selftest`.

The bundle adds test streams made with the host's ffmpeg (libx264, libx265), so their bytes follow its version.
`REFERENCE.txt` holds each stream's frame count and the MD5 of ffmpeg's own NV12 decode, which `--md5` must match.
`run.sh` decodes every stream once with `--md5`. `rate.sh` runs the timing cases: unpaced, paced at 120 fps, both eyes
at once, and with the level rewritten. `streamperf.py` ([tools/README.md](../../tools/README.md)) covers the Wi-Fi side.
