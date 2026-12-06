# monado

Monado as an in-process OpenXR runtime on the headset: the `quest2` driver and the `q2kms` compositor target, which
shows Monado's output on the panel at 120 Hz through msm-kms. The driver reads the head's orientation from the
syncboss IMU and the IPD detent from the AS5510. It also runs the tracking cameras, the Touch controllers (inputs,
orientation, haptics, and their position from their LEDs), and the wearer's presence from the proximity sensor; each
is off unless switched on. `xrtest/` is oqvr-xrtest, a small OpenXR test client for the panel.

`patches/` is the series on upstream Monado `36a2284cc7b110bd010b2b7f7dc14b8cc2b6aaf1`. Patches 0001-0016 are the
driver, the target and what they need in Monado; 0016 adds `doc/quest2-native-linux.md`, which describes the driver,
the target and the main switches. Patches 0017-0024 add measurement and experiment switches (recordings, trace
files, pacing and layer path experiments, scanout variants), all off by default. 0025 lets an application set the
floor where a controller touches it (`XR_OQVR_set_floor`, used by the WiVRn client's "Set floor").

Patches 0026-0028 are the controllers' tracking: 0026 keeps them tracked through fast swings (the gates follow the
accelerometer's prediction instead of a lagging straight-line fit), guards against a wrong solution taking over the
orientation (a large new alignment needs a longer run of poses that pass a flip test; a held hand gets the mirror
test every 300 ms) and logs each new alignment, tilt fix and loss; 0027 keeps a regained hand on its moving track and
fades out only the step from where it was last shown, over 150 ms; 0028 predicts the orientation from the gyro to
the time the application asks for (at most `OQVR_CTRL_ORIENT_PREDICT_MS`, default 80; `OQVR_CTRL_ORIENT_PREDICT=0`
turns it off). 0029 keeps every haptic pulse an application asks for (held through the spacing between
writes, merged by the strongest), writes pulses shorter than the shortest one played at less drive, lets the hands
take turns and counts requests against writes in the exit line; 0030 lets a short pulse or a stop be followed by
the next write after 20 ms instead of 100 ms. 0031 and 0032 place the threads: the compositor leaves the prime core
(CPU 7 stays free for other programs), each real-time role gets a utilisation clamp on a kernel with
`CONFIG_UCLAMP_TASK`, and `OQVR_CORE_PLAN=spread|prime|legacy` with per-role CPU lists and clamps
(`OQVR_COMP_CPUS`, `OQVR_COMP_UCLAMP` and so on) changes the layout. 0033 gives a stalled compositor its own exit
status (71 after a presented frame, 72 before any) and catches a stall before the first frame; 0034 marks the
first presented frame in a file (`OQVR_KMS_FIRST_FRAME_FILE`), so a supervisor can tell a client that showed a
frame from one that did not. 0035 ends a haptic pulse merged up to the byte already driven at its own end, so a
burst of hits no longer holds the motor at full strength. 0036-0038 keep the controllers' tilt right in fast play:
the gyro bias is learnt only at rest, not from a slow turn; poses taken on a held track level the orientation
(`OQVR_CTRL_6DOF_TILT_CHECK=0` turns this off with the tilt check) and an optical tilt fix may correct up to 90 degrees
from a longer run; the orientation uses the controller's factory IMU calibration once it is loaded. The series as
a whole is the tested runtime; 0017-0024 change nothing with their switches unset.

```
userspace/turnip/build.sh    # first: the Turnip bundle
userspace/monado/build.sh    # -> userspace/monado/out/monado.tar.xz, out/bundle/monado/
```

Needs `podman`, `git` and `curl`, and network access to snapshot.debian.org, to github.com for the Ceres Solver
2.2.0 tarball and, unless `MONADO_SRC` names a checkout that has the commit, to gitlab.freedesktop.org. The build
exports the upstream commit with `git archive`, applies `patches/series` with `git apply`, and cross-builds for
aarch64 in the same pinned `debian:trixie` image as Turnip: only the quest2 and simulated drivers, with the
constellation tracker, and no service, IPC, GUI, GL or window system. Ceres is built from its tarball (checked by
sha256) as a static library inside the runtime. Turnip, glibc, libdrm and zlib are copied from the Turnip bundle
after a check against its `SHA256SUMS`. Packages come from the same Debian snapshot as Turnip's (`DEBIAN_SNAPSHOT`;
`live` for the current mirrors). The build is reproducible in the same sense as Turnip's.

This build has no SLAM system, so `OQVR_SLAM_ENABLE=1` is refused; the cameras still serve the controllers' LED
tracking. For 6DoF head tracking, build [../slam](../slam/README.md) first: it builds Basalt and the SLAM-enabled
runtime of the same commit and series, and `RUNTIME=userspace/slam/out/runtime userspace/monado/build.sh` bundles
that runtime instead of building one (after checking its `BUILD-INFO.txt` names this commit and these patches). The
release image carries that runtime and the oqvr-slam add-on.

Bundle:

```
monado/bin/oqvr-xrtest                the test client
monado/bin/oqvr-xrtest-run            starts it with the bundle's runtime, Vulkan loader and Turnip
monado/lib/libopenxr_monado.so      the runtime
monado/lib/libvulkan.so.1           the Khronos Vulkan loader (Debian arm64)
monado/lib/libstdc++.so.6 libgcc_s.so.1
monado/lib/libvulkan_freedreno.so ld-linux-aarch64.so.1 libc.so.6 libm.so.6 libdrm.so.2 libz.so.1   from turnip/
monado/share/turnip_icd.json        Vulkan ICD manifest, from turnip/
monado/share/openxr_monado.json     OpenXR runtime manifest; library_path is relative to it
monado/share/monado/                empty config directory, so a run writes nothing into the bundle
monado/BUILD-INFO.txt SHA256SUMS
```

## The optics file

The driver refuses to start without an optics file (`OQVR_OPTICS_FILE`, schema `oqvr-optics-1`, documented at the top of
`src/xrt/drivers/quest2/q2_optics.c`); the panel is not touched then. `make_optics.py` writes it on the host from
two parts.

`lens-profile.json` holds the lens model: panel geometry, a radial Catmull-Rom curve with per-channel scale, the
nominal lens centre and the factor that turns decenter values into metres. These are default values; tune them for
your headset.

The rest is per unit and comes from your own headset, read only:

- `calibration/display/screen_offset.json` on the persist partition, as is. The script
  takes `ipd_min`, `ipd_mid` and `ipd_max` (each `ipd` in mm, `left_decenter` and `right_decenter` as `[x, y]`) and,
  if present, `Offset_Left` {`La`, `Lb`} and `Offset_Right` {`Ra`, `Rb`}. Copy the file off the headset; never
  write to that partition.
- `--ipd-codes MIN,MID,MAX`: the AS5510's reading with the IPD slider in each of its three detents, narrowest
  first. Read it from `in_magn_raw` of the IIO device named `as5510`, or from the driver's `oqvr-hmd: ipd: ...
  in_magn_raw=N` line. Without the codes the driver uses the middle detent.

```
userspace/monado/make_optics.py --screen-offset screen_offset.json --ipd-codes <min>,<mid>,<max> --out optics.json
```

The output is your headset's calibration; keep it with the headset.

## Running

The kernel needs `msm.separate_gpu_kms=1` (an `msm-kms` card for the panel and a separate GPU render node). Copy the
bundle and `optics.json` to the headset, unpack the bundle and check it from the directory holding `monado/`
(`sha256sum -c monado/SHA256SUMS`). Then:

```
monado/bin/oqvr-xrtest-run optics.json info          # runtime, system, views and Vulkan device; no session
monado/bin/oqvr-xrtest-run optics.json run 30        # 30 s on the panel, fixed head pose
monado/bin/oqvr-xrtest-run optics.json imu 30        # the same, head orientation from the IMU
monado/bin/oqvr-xrtest-run optics.json imu           # until it is stopped (SIGTERM or Ctrl-C)
monado/bin/oqvr-xrtest-run optics.json align 30      # alignment marks
```

SECONDS is 5..86400; `run` and `imu` without it run until a signal ends them.

Start with `info`: it loads the runtime and makes the Vulkan device without changing the
display. `run` shows a world-locked sky grid with a yellow ring straight ahead. `align` adds the driver's
lens-centre crosses and, per eye, an up arrow and the eye's letter (L red, R green) near the centre, plus an orange
cross 2 m ahead: a wrong eye, rotation or mirror shows as a wrong letter, a sideways or down arrow or a mirrored
letter, and the two crosses fuse only if both eyes' images converge at 2 m. `depth KIND SECONDS` draws a depth
test scene while one parameter (`ipd`, `dx`, `dy` or `dv`; see the top of `xrtest/oqvr-xrtest.c`) steps through its
range. `oqvr-xrtest --timecode FILE` draws a frame-counter strip for a camera at the lens and logs each submitted
frame; [tools/latency](../../tools/latency/README.md) builds it for the PC and reads the strip back.

The target takes the panel's plane over from the console and gives it back when the process ends. There is no
time limit: a SIGTERM, SIGINT or SIGHUP ends a run cleanly (oqvr-xrtest ends its session, the target gives the
console back), with oqvr-xrtest's alarm 15 s later as the backstop. The target's watchdog gives the console back and
exits when the compositor stalls: a present that takes over 3 s, or none for 5 s while a session runs
(`OQVR_KMS_STALL_MS`); a test can still set a time limit with `OQVR_KMS_MAX_SECONDS`. If the process dies, the kernel
puts the console back when the card's last file closes. The runtime's other switches
(`OQVR_OPTICS_IPD`, `OQVR_PANEL_ROT`, `OQVR_KMS_DIVISOR`, ...) pass through from the environment. oqvr-xrtest prints
one `exit: N (...)` line; its codes are at the top of its source.

Other OpenXR applications run through the OpenXR loader with `XR_RUNTIME_JSON=$PWD/monado/share/openxr_monado.json`
and the environment `oqvr-xrtest-run` sets; the WiVRn client in [../wivrn](../wivrn/README.md) is one. The compute
compositor path is refused, so `XRT_COMPOSITOR_COMPUTE=0` is required.

The controllers (`OQVR_CTRL_ENABLE=1`) need nothing else for their inputs and orientation. Their position from the LEDs
(`OQVR_CTRL_6DOF=1`) needs the tracking cameras and each controller's own calibration (`OQVR_CTRL_CAL_DIR`, see the top
of `q2_cstl.h`). The wearer's presence (`OQVR_PROX_MODE=on`) needs the proximity sensor's per-unit thresholds
(`OQVR_PROX_CAL_FILE`, see `q2_comfort.h`).
