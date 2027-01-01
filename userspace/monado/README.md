# monado

[Monado](https://monado.freedesktop.org/) is the headset's OpenXR runtime. It runs as a service, `monado-service`, that
reads the sensors and is the only program that shows anything on the panel; VR applications connect to it. This folder
holds the patches on upstream Monado, a test application and the script that makes the optics file. The upstream commit
is pinned in the recipe `meta-oqvr/recipes-oqvr/oqvr-monado`.

## What the patches add

`patches/` holds 205 patches, applied in the order of `patches/series`. [PATCHES.md](PATCHES.md) lists them, and those in
`patches-debug/`, which a build applies only when asked. By area:

- **The `quest2` driver**: head tracking from the IMU and, with [slam/](../slam/README.md), the cameras; the Touch
  controllers' buttons, vibration and position from their LEDs; a connected gamepad; the proximity sensor; the lens slider.
  The IMU's axes are in [docs/hardware/syncboss.md](../../docs/hardware/syncboss.md#axes).
- **The `q2kms` output**: shows frames on the panel without a window system, and gives the panel back to the text
  console when the service ends or stalls.
- **Pacing and priorities**: frame rates below the panel's 120 Hz, and which CPU each thread runs on
  ([core plan](../../docs/developer-guide.md#which-cpu-does-what)).
- **The system menu, warnings and the boundary**, drawn over every application.
- **Passthrough**: the room through the tracking cameras, in grey. Off, and not run on a headset; the app has no setting for
  it. Everything is drawn as if 1.5 m away, so near things appear out of place. No application gets a picture.
- **A SteamVR driver** that connects SteamVR to the service ([steamlink/](../steamlink/README.md)).

`doc/quest2-native-linux.md` in the patched tree describes the driver, the output and their switches. They are
environment variables that start with `OQVR_`. On the headset [wivrn/oqvr-wv-run](../wivrn/oqvr-wv-run) sets them.
Those for measuring only are marked in [PATCHES.md](PATCHES.md).

## The optics file

The driver does not start without an optics file, which describes the lenses of one headset. On a launch from the app,
Linux makes it by itself from the headset's own calibration. To make one by hand:

```sh
userspace/monado/make_optics.py --screen-offset screen_offset.json --ipd-codes <min>,<mid>,<max> --out optics.json
```

- `screen_offset.json` is `calibration/display/screen_offset.json` from the headset's persist partition. Copy it; never
  write to that partition.
- The three codes are the lens slider's sensor readings (`in_magn_raw` of the IIO device `as5510`) at its three stops,
  narrowest first.
- `--uniformity uniformity.json` (the file beside it) adds a correction of the panel's white, which is bluish, to D65.
  `OQVR_WHITE_POINT=1` in the environment of `oqvr-wv-run`, or of `oqvr-steamvr service`, applies it, at the cost of about
  15 % of the brightness. It is off by default and has not run on a headset. A file whose values are not plausible is
  left out, and `make_optics.py` says why.
- `lens-profile.json` is the lens model all headsets share. `--profile` takes another.

The result is one headset's calibration: don't publish it.

## The test application

`oqvr-xrtest` draws a simple scene, to check the display without a game or a PC. The bundle `monado.tar.xz` runs it
together with the service. The kernel needs `msm.separate_gpu_kms=1`, which the release's command line sets, and nothing
else may be using the panel:

```sh
monado/bin/oqvr-xrtest-run optics.json info       # checks the service and the GPU; shows nothing
monado/bin/oqvr-xrtest-run optics.json run 30     # a sky grid for 30 s
monado/bin/oqvr-xrtest-run optics.json imu 30     # the same, following the head
monado/bin/oqvr-xrtest-run optics.json align 30   # alignment marks
```

Start with `info`. In `align`, each eye shows an upright arrow and its own letter (L red, R green). A wrong eye, rotation
or mirror shows as a wrong letter, a turned arrow or a mirrored letter, and the cross 2 m ahead fuses only when both eyes
converge there. Ctrl-C or a SIGTERM ends a run cleanly.

To run your own application, see [userspace/](../README.md#how-they-run-together).
