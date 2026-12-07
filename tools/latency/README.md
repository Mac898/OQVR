# tools/latency: stream latency through the lens

A camera at the lens reads a frame counter the PC application draws. For each camera frame the tools compute the
PC's `CLOCK_MONOTONIC` when the headset's panel showed a frame, minus the PC's `CLOCK_MONOTONIC` when the application
submitted that frame (`xrEndFrame` returned). That covers the server's compositing and encoding, the network,
decoding, the headset client's compositor, scan-out and the panel's flash.

The measurement is the same for any client the same PC server streams to. It compares the WiVRn client under Linux
with WiVRn's Android client on stock Android, with the same application, encoder, bitrate, refresh rate and camera.

## Parts

- `userspace/monado/xrtest/oqvr_timecode.h`: the strip, 21 slots of 1.5 degrees on the optical axis. It holds two
  white markers (the left one two slots wide), two black spacers, and 8 bits of a Gray-coded frame counter, each bit
  with its complement cell.
- `oqvr-xrtest --timecode FILE [--timecode-locate S]` draws the strip on top of the test scene and writes one line per
  submitted frame to FILE. `xrtest-host.sh build` compiles it for the PC. `xrtest-host.sh run ...` runs it as an
  application of a running WiVRn server (`XR_RUNTIME_JSON` set to the server's `openxr_wivrn.json`).
  `OQVR_XRTEST_TC_SCALE` (0.2 to 1), `OQVR_XRTEST_TC_UP_DEG` and `OQVR_XRTEST_TC_RIGHT_DEG` (-20 to 20) shrink and
  move the strip for a camera that cannot sit at the eye point.
- `oqvr_lat.py align | capture | analyze | compare | selftest` (Python 3, numpy, and Pillow for MJPEG cameras).
  `selftest` runs a synthetic rig on the PC alone and needs no camera.

The camera looks into the lens, but the room can show at the edges. `align` and `capture` reduce each frame to
numbers in memory and drop it. `capture` writes only `cam.csv` (timestamp, sequence, the 21 slot means and a repeat
flag per frame) and `cam.json` (camera mode, strip geometry). No picture is written or shown. Only `/dev/videoN` is
accepted.

## Hardware

- A PC running a WiVRn server, and the headset connected to it (either system).
- A camera at the left lens, on a V4L2 device. Either:
  - a UVC webcam with an uncompressed mode at 25 fps (30 or 15 fps lock to a 120 or 90 Hz panel and leave a phase
    bias), manual exposure of one panel period (`v4l2-ctl -d /dev/videoN -c auto_exposure=1 -c
    exposure_time_absolute=83` at 120 Hz), fixed gain and focus, and `--source-fps 0`;
  - or a camera with a clean HDMI output into a USB capture card: manual exposure 1/125 s, manual focus, fixed ISO,
    PAL (50 Hz) output without overlays, and `--source-fps 50` (the default). Use `--format MJPG --size 1920x1080
    --fps 60` when the card offers it. The card then repeats a frame now and then, and `analyze` uses those repeats
    to put every sample back on the camera's own clock. A card that takes every n-th frame instead needs runs of at
    least 2 minutes (`analyze` warns otherwise).
- A cloth over the gap between camera and lens. The headset lies still with its display kept on. On stock Android,
  tape over the proximity sensor between the lenses.

## Running

1. `tools/latency/xrtest-host.sh build` (podman, once).
2. Start the scene in its locate phase so the strip can be placed: `xrtest-host.sh run --timecode /dev/null
   --timecode-locate 3600 --seconds 3600`. Then `python3 -I tools/latency/oqvr_lat.py align --device /dev/video0
   --format MJPG --size 1920x1080 --fps 60` prints, once a second, the slot size, place, tilt, contrast, dark level,
   focus, decode rate and what to change. Aim for slots of 20 px or more, tilt within 1.5 deg, dark level under 40,
   decode rate of 80 % or more, and the line ending in `good`. Then leave camera, lens, focus, exposure and the
   headset alone.
3. One run: `oqvr_lat.py capture --device /dev/video0 --format MJPG --size 1920x1080 --fps 60 --seconds 120 --out
   DIR`, then in a second terminal `xrtest-host.sh run --timecode DIR/app.csv --timecode-locate 5 --seconds 140`.
4. `oqvr_lat.py analyze --cam DIR --app DIR/app.csv` writes `DIR/result.json` and prints the summary.
5. To compare two systems, take three or more runs on each with the rig untouched (A B A brackets drift), then
   `oqvr_lat.py compare --a A1/result.json A2/result.json ... --b B1/result.json ...`. It prints B - A of the per-run
   means with a 95 % interval from the run-to-run spread, split into photon - predictedDisplayTime (stream and
   display) and predictedDisplayTime - wait (the runtime's pacing of the application).

On stock Android, WiVRn's Android client must speak the server's protocol: build it from the same upstream commit as
the server (`wivrn-server --version`).

## What the numbers mean

- Absolute values include the rig's own delay. A capture chain can add tens of ms, and a webcam stamps at its own
  point of the exposure. The delay is the same for both systems with the same rig, mode and placement, so the
  difference is unbiased. `--readout-ms` and `--offset-ms` only shift both. Compare runs taken in the same capture
  mode.
- Per sample, the exposure window blurs the flash time by up to half a panel period (sd about 2.4 ms at 120 Hz). A
  run's mean is good to about 0.15 ms statistically. The printed phase bound is the systematic part.
- The runtime's pacing moves the number between runs by a few ms, so compare several runs a side.
- `result.json` also holds the rig model's bleed per cell, the timestamp line and the clock-slip fit.
