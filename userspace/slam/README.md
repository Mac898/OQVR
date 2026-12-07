# slam

The SLAM add-on for 6DoF head tracking. It builds [Basalt](https://gitlab.freedesktop.org/mateosss/basalt)'s
visual-inertial odometry as a VIT library (`libbasalt.so`, the Monado fork of Basalt), which Monado's SLAM tracker
loads at run time, and the SLAM-enabled build of the Monado runtime it pairs with. The quest2 driver feeds Basalt two
tracking cameras and the IMU. Basalt returns the head's position and orientation.

```
userspace/slam/build.sh                                 # -> userspace/slam/out/oqvr-slam.tar.xz, out/bundle/slam/,
                                                        #    out/runtime/libopenxr_monado.so
userspace/turnip/build.sh                               # the Turnip bundle, for Monado
RUNTIME=userspace/slam/out/runtime userspace/monado/build.sh   # the Monado bundle with that runtime
```

Needs `podman`, `git` and `curl`, and network access to snapshot.debian.org, to github.com for the OpenCV 4.10.0
and Ceres Solver 2.2.0 tarballs, and to gitlab.freedesktop.org, github.com and gitlab.com for Basalt and its
submodules. `BASALT_SRC` can name a recursive clone that has them. `MONADO_SRC` can name a Monado checkout that has
the commit, such as `userspace/monado/out/monado`.

The build fetches Basalt at `df6e970c8da7636eb401a09e3317fbeaaf829b9a`, unpatched, and the submodules the library
builds from, each at the commit Basalt's tree records: basalt-headers with Sophus, cereal and Eigen, opengv, CLI11
and magic_enum. It exports each with `git archive`, so local edits in a checkout never reach the build. It
cross-builds in the image and Debian snapshot Monado uses ([shared switches](../README.md#building)), for ARMv8.2-A
with dotprod (the Snapdragon XR2's cores):

- OpenCV 4.10.0 from its tarball (checked by sha256), static, with only the modules Basalt and Monado's tracker use
  (core, imgproc, imgcodecs, highgui, video, calib3d, features2d, flann) and no codecs but PNG.
- `libbasalt.so` alone (`BASALT_BUILD_SHARED_LIBRARY_ONLY`), single precision, no GUI, OpenCV linked in.
- Monado at the commit of [../monado](../monado/README.md) with its `patches/series`, configured as there plus OpenCV
  and `XRT_FEATURE_SLAM`. Only `libopenxr_monado.so` is kept, in `out/runtime/`, with a `BUILD-INFO.txt` that names
  the commit and the series. The runtime needs no library beyond the Monado bundle's.

`VITCHECK=1` (the default) then loads the bundle's `libbasalt.so` through VIT under qemu-user, the way Monado does,
and feeds it a second of synthetic camera pairs and IMU samples (`vitcheck.c`). `VITCHECK=0` skips it.

Bundle (unpacked at `/opt/oqvr` in the root image, so the library is `/opt/oqvr/slam/lib/libbasalt.so`):

```
slam/lib/libbasalt.so                Basalt's VIT library, OpenCV inside
slam/lib/libtbb.so.12 libfmt.so.10   its libraries from Debian arm64; glibc and libstdc++ come from the Monado bundle
slam/share/basalt-q2-config.json     Basalt's VIO settings for Monado (data/msd/msdmo_config.json, unchanged)
slam/share/basalt-q2.toml.in         a VIT config template, only for runs with SLAM_CONFIG
slam/BUILD-INFO.txt SHA256SUMS
```

Licences: Basalt, basalt-headers, opengv, CLI11 and cereal are BSD-3-Clause. Sophus, magic_enum and fmt are MIT,
Eigen MPL-2.0, OpenCV and oneTBB Apache-2.0.

## Running

The SLAM tracker is off unless `OQVR_SLAM_ENABLE=1`. Point Monado at the library and give the driver the headset's
own camera and IMU calibration (`camera_calibration.json` and `imu_calibration.json`, or `online_calibration.json`,
from the headset's `/persist/calibration/`; see `q2_calib.h`):

```
VIT_SYSTEM_LIBRARY_PATH=/opt/oqvr/slam/lib/libbasalt.so OQVR_SLAM_ENABLE=1 OQVR_HMD_CALIB_DIR=<dir> ...
```

with `slam/lib` on the library path next to the Monado bundle's `lib`. The Android app copies those files into
Linux's `/tmp/oqvr/persist` at each launch ([../../apk](../../apk/README.md)). If you copy them by hand, only read
that partition. The driver turns the calibration into Basalt's files itself, in `OQVR_SLAM_DIR` (default
`/tmp/oqvr/slam-run`), with `OQVR_SLAM_THREADS` threads (default 2) on `OQVR_SLAM_CPUS`. The cameras need a program
that starts them on the sensor hub (`OQVR_CAM_CTL`; [../oqvr-cam](../oqvr-cam/README.md) sends the commands). Every
switch is described at the top of `src/xrt/drivers/quest2/q2_tracker.h` and in `doc/quest2-native-linux.md` of the
patched Monado tree. The calibration is per headset: never put it into a bundle.

## The calibration check: `oqvr-tcal`

A calibration file the driver cannot load makes the whole runtime refuse to start, so a client asked for SLAM with a
bad file would show nothing. `oqvr-tcal` checks beforehand whether the driver will load a directory's two files and
whether they look like this headset model's. It is Python with the standard library only. The root image carries it
at `/opt/oqvr/bin/oqvr-tcal`.

```
oqvr-tcal check DIR [--step N] [--derived FILE]     # one line OQVR_TCAL ok ... (exit 0) or OQVR_TCAL refused WHY (1)
```

It checks three things:

- The driver's own loading rules (`q2_calib.c`): sections, camera ids, models, sizes, ranges, rigid transforms,
  finite numbers. It is stricter on NaN and repeated keys.
- This model's layout: four forward cameras (upper left, lower left, lower right, upper right) mirrored in pairs
  within 5 mm, wide-angle fisheye lenses, and the IMU's rectification within 5 degrees and 5 % of the fixed axis swap
  (the runtime's own limit).
- The driver's KB4 conversion on the same pixel grid, which must follow the lens model within 0.25 px up to 75
  degrees and 0.2 px on average.

Its output line names no calibration value. `--derived` writes the converted numbers for an offline comparison with
the driver's. The bring-up's `tcal` stage ([../../docs/initramfs.md](../../docs/initramfs.md)) runs it on the files the
app carries and places only a checked copy where the lobby's runtime reads it.
