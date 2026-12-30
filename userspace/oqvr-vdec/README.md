# oqvr-vdec

A test for the video decoder: it feeds an H.264 or HEVC file through the kernel's decoder and reports frames, speed and
latency.

```sh
oqvr-vdec --list                       # the decoders
oqvr-vdec --md5 FILE                   # decode, with the checksum of the pictures
oqvr-vdec --fps 120 --rate 120 FILE    # at a stream's pace, with the latency of each frame
```

`--rate` tells the decoder the frame rate, which sets its clock; without it a fast stream may not keep up. `--help`
lists all options. What the hardware manages is in
[docs/hardware/video-decode.md](../../docs/hardware/video-decode.md).

The recipe `oqvr-vdec` builds the tool. The test streams are made on a PC with ffmpeg:

```sh
KSRC=<linux 6.18 tree> userspace/oqvr-vdec/build.sh bundle   # out/oqvr-vdec.tar
```

In the bundle, `run.sh` decodes every stream once and `rate.sh` runs the speed tests. The checksums must match those in
`REFERENCE.txt`.

`oqvr-nv12check FILE.h265` checks that the GPU reads a decoded picture with the right colours: PASS or FAIL for each
channel, for 8-bit and 10-bit streams. `--selftest` runs its GPU half on any Vulkan device. The recipe
`oqvr-hellovr` builds it.
