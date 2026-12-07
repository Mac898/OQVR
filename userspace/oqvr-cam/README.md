# oqvr-cam

A static aarch64 capture tool for the four Quest 2 tracking cameras (OV7251, triggered by the syncboss MCU) on the
mainline kernel with qcom camss. It uses the media controller, V4L2 subdev and V4L2 ioctls directly (no media-ctl,
v4l2-ctl or libv4l) and writes camera commands to `/dev/syncboss0`. The tool is `oqvr-cam.c`. Packet encoding and
reply parsing are in `oqvr_cam_proto.h`. The MCU commands are described in
[hardware/syncboss.md](../../docs/hardware/syncboss.md).

## What it does, in order

1. `/dev/media0`: `MEDIA_IOC_G_TOPOLOGY`. For each selected camera N it resolves
   `ov7251 -> msm_csiphyP -> msm_csidP -> msm_vfeP_rdi0 -> msm_vfeP_video0`, with P from the camera -> CSIPHY map
   (default cam0..3 -> 0,1,2,3: MCU mask bit N streams on CSIPHY N, observed with all four cameras streaming one at a
   time and together). The DT sensor nodes keep the downstream csiphy cells, which oqvr-cam does not map by. The
   sensor must be the source of the enabled link into csiphyP pad 0 and named `ov7251*`. Device nodes come from the
   interface links and `/sys/dev/char/M:m/uevent`.
2. Links: clears any other enabled link into csidP pad 0 / rdi0 pad 0, enables csiphyP:1 -> csidP:0 and
   csidP:1 -> rdi0:0.
3. Formats: asks the sensor for Y10 640x481 (`--fmt`, `--size`; the MCU sends RAW10, and a Y8 path gets no frames), then sets what the sensor reports on csiphy,
   csid (sink and source) and rdi0, and checks each source pad. The camss link validation needs the whole chain to
   match the sensor. The video node gets GREY (Y8) or Y10P (Y10), 1 plane; 4 MMAP buffers are queued.
4. Opens `/dev/syncboss_control0` (replies), then `/dev/syncboss0` (the MCU comes out of reset).
5. `VIDIOC_STREAMON` on every video node (camss powers the sensors).
6. MCU commands with the camera mask (bit N = camera N), each followed by a wait for its `0x7d` reply:
   `0x2e` init -> `0xa2` trigger config (unless `--no-a2`) -> `0xa4` sync config (only with `--a4`) -> `0x2c` start.
   `0x2e` and `0x2c` must answer status 0. `0xa2`/`0xa4` are recorded but not required.
   With `--a3 before|after`: the SET_DATA frame rate (type `0x03`, item `0xa3`, one entry `{u32 camera mask, u32
   shutter period us}` = 1e6 / `--fps`: `03 16 09 a3 <mask> <period>`, 12 bytes) right after `0x2e` (before) or
   right after `0x2c` (after), and no `0xa2`. Only 30..60 fps (period 16666..33333 us, the sensor's range; the
   kernel allows 16666..33334). It must answer status 0, else the capture stops there (`0x2d`). The rate is not
   inert on the MCU: it also re-times the controllers' LED cadence.
7. Captures until every camera has `--frames` frames or `--timeout` seconds pass, one `oqvr-cam frame` line per frame.
7b. Only with `--exposure US --gain G` (both or neither), during the capture, once every camera has delivered 3
   frames (after the MCU's first schedule commit, which replaces slot tables written before it): one SET_DATA packet
   (type `0x03`, item `0xa1` frame config in data[0]: `03 15 95 a1 <4 records>`, 152 bytes) with four 37-byte
   little-endian records, one per slot of the MCU's rotating 4-slot schedule (one slot per trigger pulse), the same
   exposure and gain in each: u32 mask, u32 frame tag 1, 2, 3, 4, u16 exposure us, u16 gain, u32 0, u8 n_extra 0,
   20 zero bytes. oqvr-cam enforces the limits itself (options and encoder): mask nonzero within 0xf, exposure
   38..12000 us, gain 16..248, tag 1..4, all tail bytes zero, 1..4 records. Outside these limits the MCU firmware may
   assert and reset (the stream drops); inside them it reverts a value it rejects and answers an error status. The
   outcome (`ok`, `status`, `refused`, `noreply`; `notsent` if the 3-frame wait was never met) is a record line; the
   capture goes on either way. Without the options nothing is sent.
7c. Only with `--sof N`: `/dev/syncboss_stream0` is opened read-only before the first command and read during the
   capture. The first N records of each packet type (the IMU's 0x50: 2) are printed raw (`oqvr-cam sof rec`: the driver
   header and up to 48 packet bytes), at the end the count per type, the header's time-offset states and, for the
   shutter types 0xe0/0xfe under their inferred layouts, the camera masks and the MCU-time intervals. Nothing is
   written to the stream device.
8. Always (success, error, SIGINT/SIGTERM/SIGHUP): `0x2d` stop if any command reached the driver, `STREAMOFF`,
   last frame to PGM, unmap, close, links back to disabled. A 10 s alarm bounds the cleanup (exit 4).

The only packets it can build are types 0x2c, 0x2d, 0x2e, 0xa2, 0xa4 and SET_DATA 0x03 with items 0xa1 and 0xa3
only (`q2_pkt_build()` refuses all other types and items and any value outside the limits above; 0xa1 and 0xa3 are
items, never packet types; the selftest checks all 256 types and all 256 items).

## Usage

```
oqvr-cam [--cams 0,1,2,3|all] [--frames N] [--timeout S] [--fps HZ] [--no-a2] [--a3 before|after] [--sof N]
         [--a4 MODE] [--exposure US --gain G] [--out DIR] [--size WxH] [--fmt Y8|Y10] [--map P0,P1,P2,P3]
         [--buffers N] [--settle-ms MS] [--media DEV] [--sb DEV] [--sbctl DEV] [--sbstream DEV] [--dry-run]
oqvr-cam --selftest
oqvr-cam --help
```

`--help` prints each option's range and default. `--dry-run` resolves and prints the routes and changes nothing (no
link, no syncboss). `--selftest` checks the encoder against fixed byte strings and exits.

### Split modes (another program streams the cameras)

For a program that opens the video nodes and streams them itself (for example a tracking runtime), oqvr-cam can do
the two halves separately; neither captures or writes files:

- `oqvr-cam --setup-only --cams LIST [--fmt Y8|Y10] [--size WxH] [--map ..]`: steps 1-3 only (routes, links, formats,
  the video node format), then prints `oqvr-cam nodes=/dev/videoA,/dev/videoB` in camera-id order and exits with the
  links left enabled. No syncboss, no STREAMON.
- `oqvr-cam --mcu start --cams LIST [--fps HZ] [--no-a2] [--a3 before|after] [--a4 MODE] [--settle-ms MS]`, run after
  that program's STREAMON: the settle wait, then `0x2e` init -> (`0xa3` rate) -> `0xa2` trigger -> (`0xa4`) -> `0x2c`
  start (-> `0xa3` with `after`), the same packets as a capture. Exit 0 when `0x2e` and `0x2c` answer status 0; on a failure after a command reached the driver it sends
  `0x2d`. The cameras stay started after a successful start (the other program keeps `/dev/syncboss0` open; the
  driver stops them at its last close anyway).
- `oqvr-cam --mcu stop --cams LIST`, run before that program's STREAMOFF: `0x2d` stop only.

`--exposure`/`--gain`, `--out`, `--dry-run` and `--sof` are refused with either mode, `--a3` with `--setup-only`, and
the two modes with each other.

## Output

```
oqvr-cam 8 cams=0xf frames=30 timeout=10 fps=30 a2=1 a4=off fmt=Y10 640x481 out=/tmp/oqvr/cam dry-run=0 settle-ms=20 fc=8000us/64
oqvr-cam route cam=0 sensor='ov7251 20-0070' /dev/v4l-subdev27 phy=2 ... video=/dev/video6
oqvr-cam cam=0 setup fmt=Y10 640x481 pixfmt=Y10P bpl=800 size=384800 bufs=4
oqvr-cam sb open ok
oqvr-cam streamon ok cams=0xf
oqvr-cam sb op=0x2e name=init mask=0xf seq=0x10 len=7 write=ok reply=0x0 ms=..
oqvr-cam sb op=0xa2 name=trigger mask=0xf seq=0x11 len=39 write=ok reply=0x102 ms=.. (unsupported)
oqvr-cam sb op=0x2c name=start mask=0xf seq=0x13 len=7 write=ok reply=0x0 ms=..
oqvr-cam frame cam=0 n=0 seq=0 t_ms=.. mean=.. row0=0,0,4,64,64,64,4,872 lines=474 exp_us=9006 row0_fnv=xxxxxxxx
oqvr-cam frame cam=0 n=2 seq=2 t_ms=.. mean=.. row0=0,0,4,64,64,64,0,208 lines=52 exp_us=988 row0_fnv=xxxxxxxx
oqvr-cam sb op=0x03 name=frame_config mask=0xf seq=0x15 len=152 write=ok reply=0x0 ms=..
oqvr-cam fc exp_us=8000 gain=64 recs=4 after_frames=3 result=ok t_ms=..
oqvr-cam frame cam=0 n=4 seq=4 t_ms=.. mean=.. row0=0,0,4,256,256,256,4,656 lines=420 exp_us=7980 row0_fnv=xxxxxxxx
oqvr-cam sb op=0x2d name=stop mask=0xf seq=0x14 len=7 write=ok reply=0x0 ms=..
oqvr-cam cleanup status=ok stop=sent
oqvr-cam cam=0 frames=30 req=30 fps=30.00 dt_min_ms=.. dt_max_ms=.. dropped=0 short_bytes=0 fmt=Y10 640x481 bits=10 mean=.. min=.. max=.. first=/tmp/oqvr/cam/cam0-first.pgm last=/tmp/oqvr/cam/cam0-last.pgm status=ok
oqvr-cam fc cam=0 before=3 after=27 lines_before=52 lines_after=420 changed=26/27 pattern=all
oqvr-cam result exit=0
```

Per-camera `status`: `ok` (all frames), `short` (some), `noframes`, `setup` (never started). `fps` and `dt_*` come
from the V4L2 buffer timestamps; `dropped` from gaps in the buffer sequence numbers; mean/min/max over every pixel
of every frame (all 481 lines, including the embedded line). Each `oqvr-cam frame` line: `n` the frame index, `seq` the
buffer sequence, `t_ms` its V4L2 timestamp relative to the `0x2c` reply (the `oqvr-cam fc` line's `t_ms` uses the same
origin, so frames before and after the `0xa1` can be told apart), `mean` over rows 1.. (row 0 excluded), `row0` the
first 8 values of row 0 (the sensor's embedded line: each 8-bit register value is one sample, x 4 in Y10), `lines`
the exposure in lines from row 0 values 6 (high) and 7 (low byte), `exp_us` = lines x 19 us (approximate line time;
52 lines ~ 1000 us), and `row0_fnv` an FNV-1a hash of all of row 0 (it changes on every frame, so it is no
"changed" signal). Values 3..5 follow the gain (0x10 -> 64, 0x40 -> 256 in Y10).

With `--exposure/--gain`, one `oqvr-cam fc cam=N` line per camera at the end: frames before and after the send (by
`t_ms`), `lines_before` (the last frame before it), `lines_after` (the last changed frame's, else the last frame's),
`changed=n/m` (frames after the send whose lines differ from `lines_before`) and `pattern`: `all` (every frame from
the 1st, 2nd or 3rd after the send on), `1in4` (exactly every 4th frame, at least two: one schedule slot of four),
`none`, `other`. PGMs are 8-bit (Y8) or 16-bit big-endian, maxval 1023 (Y10).

Exit codes: 0 every camera delivered frames; 1 usage; 2 streamed but at least one camera delivered none; 3 setup
failed (routes, links, formats, buffers, syncboss open, STREAMON, `0x2e`/`0x2c` refused, failed or unanswered);
4 frames OK but the cleanup failed (stop write refused, STREAMOFF or link restore error, cleanup timeout).

## Build

```
KSRC=<linux 6.18 tree> userspace/oqvr-cam/build.sh    # -> userspace/oqvr-cam/out/oqvr-cam, SHA256SUMS
```

Needs `aarch64-linux-gnu-gcc` with a static glibc. `KSRC` provides the uapi headers (`make headers_install` into
`out/`); the source tree of `kernel/build.sh` works. With `qemu-aarch64` installed the build runs `--selftest`. The
binary is reproducible: stripped, no build id, source paths mapped.
