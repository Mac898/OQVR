# oqvr-cam

A capture and set-up tool for the four tracking cameras. The kernel receives their pictures and the sensor hub
(syncboss) powers and triggers them, so the tool sets up both sides. It is static and needs no other library. Monado
uses it to start the cameras for head tracking. The hardware is described in
[docs/hardware/cameras.md](../../docs/hardware/cameras.md).

The display must be on: the cameras are triggered by its refresh.

```sh
oqvr-cam --cams all --frames 30 --out /tmp/cam     # capture; saves the first and last frame of each camera
oqvr-cam --dry-run                                 # show the routes, change nothing
oqvr-cam --cams 0 --exposure 8000 --gain 64        # with a fixed exposure (µs) and gain
```

**The pictures show the room.** The tool writes them only to `--out`.

`--help` prints every option with its range. The tool prints one line per frame and a summary per camera with `status=ok`,
`short` or `noframes`. Exit codes: 0 every camera delivered frames, 1 usage, 2 a camera delivered none, 3 the set-up
failed, 4 the clean-up failed.

For a program that streams the cameras itself, two modes do the halves separately:

- `oqvr-cam --setup-only --cams LIST` sets up the links and formats and prints the video nodes. The program then starts
  streaming on them.
- `oqvr-cam --mcu start --cams LIST` and `oqvr-cam --mcu stop --cams LIST` start and stop the trigger. Stop before the
  program ends its streams.

The tool sends the sensor hub only camera commands and checks every value against limits, because its firmware can
reset on values outside them. `oqvr_cam_proto.h` has the packets.
