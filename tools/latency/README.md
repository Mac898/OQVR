# tools/latency

Measures the delay of a stream, from the moment the PC application hands a frame over to the light that leaves the
panel. The PC application draws a frame counter, a camera at the lens reads it back, and both use the PC's clock. Use it
to compare two systems with the same rig, for example this project's client with WiVRn on Android.

The camera points into the lens, but the room can show at the edges. The tools turn each picture into numbers in memory
and drop it; no picture is written.

## What you need

- A PC with a WiVRn server, and the headset connected to it.
- Python 3 with numpy, `podman`, and Pillow for cameras that send MJPEG.
- A camera at the left lens. Either a webcam with an uncompressed mode at 25 fps, or a camera with a clean HDMI output
  into a USB capture card, set to 50 Hz. Set exposure, gain and focus by hand; the exposure should be about one refresh.
- A cloth over the gap between camera and lens. The headset lies still with its display kept on. On Android, tape over
  the proximity sensor.

## Measuring

```sh
C="--device /dev/video0 --format MJPG --size 1920x1080 --fps 60"      # your camera
tools/latency/xrtest-host.sh build                                    # once

# 1. Place the camera until the line ends in "good" (the scene runs in another terminal)
tools/latency/xrtest-host.sh run --timecode /dev/null --timecode-locate 3600 --seconds 3600
python3 -I tools/latency/oqvr_lat.py align $C

# 2. One run: capture, then start the scene in another terminal
python3 -I tools/latency/oqvr_lat.py capture $C --seconds 120 --out DIR
tools/latency/xrtest-host.sh run --timecode DIR/app.csv --timecode-locate 5 --seconds 140

# 3. The result, and the comparison of several runs
python3 -I tools/latency/oqvr_lat.py analyze --cam DIR --app DIR/app.csv
python3 -I tools/latency/oqvr_lat.py compare --a A1/result.json A2/result.json --b B1/result.json B2/result.json
```

Give a webcam `--source-fps 0`; the default, 50, is for the 50 Hz camera on a capture card. `--help` lists the rest, and
`selftest` checks the calculation without a camera.

## Reading the numbers

- A single value includes the camera's own delay, which can be tens of ms. Only the difference between two systems
  measured with the same rig is meaningful.
- The runtime's pacing moves the result by a few ms from run to run. Take three or more runs of each system, by turns.
- On Android, build WiVRn's client from the same upstream commit as the server.
