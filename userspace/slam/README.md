# slam

6DoF head tracking: [Basalt](https://gitlab.freedesktop.org/mateosss/basalt), a visual-inertial odometry library that
Monado loads at run time. The driver gives it two tracking cameras and the IMU, and it returns the head's position and
orientation. The recipes `oqvr-basalt` and `oqvr-opencv` build it, with patches that make it cheaper without changing its
results. Settings for Basalt are in the bundle's `slam/share/`.

Licences: Basalt, basalt-headers, opengv, CLI11 and cereal are BSD-3-Clause. Sophus, magic_enum and fmt are MIT,
Eigen MPL-2.0, OpenCV and oneTBB Apache-2.0.

## Using it

The lobby turns it on when the app's "6DoF tracking in the lobby" is on. By hand, use `OQVR_WV_SLAM=1` with
[oqvr-wv-run](../wivrn/README.md#running-it-by-hand). It needs the headset's own `camera_calibration.json` and
`imu_calibration.json`, which the app copies from Android at each launch. If you copy them yourself, only read that
partition. They belong to one headset: never put them into a bundle or a repository. The driver's switches are described
in `src/xrt/drivers/quest2/q2_tracker.h` of the patched Monado tree.

## The calibration check

A calibration file the driver cannot load would leave the user without any picture. `oqvr-tcal` checks the files first,
and the lobby falls back to orientation-only tracking when it refuses them:

```sh
oqvr-tcal check DIR      # OQVR_TCAL ok ... or OQVR_TCAL refused WHY
```

It applies the driver's own loading rules, then compares the camera layout, the lenses and the IMU's alignment with what
a Quest 2 should have. A refusal names the camera or sensor, the measure and its limit.
