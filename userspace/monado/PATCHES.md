# monado patches

The series on upstream Monado `36a2284cc7b110bd010b2b7f7dc14b8cc2b6aaf1`, applied in the order of `patches/series`
with `git apply` by `build.sh`. The patches are under BSL-1.0, Monado's licence ([patches/LICENSE](patches/LICENSE)).

0001-0016 are the driver, the target and what they need in Monado. 0017-0024 add measurement and experiment switches,
all off by default: they change nothing with their switches unset. The series as a whole is the tested runtime.

- **0001** [0001-render-draw-the-distortion-mesh-without-back-face-cu.patch](patches/0001-render-draw-the-distortion-mesh-without-back-face-cu.patch):
  draws the distortion mesh without back-face culling. A device whose vertex matrix mirrors the view (a panel mounted
  rotated) had its whole mesh culled away.
- **0002** [0002-c-client-ipc-import-a-duplicate-of-the-compositor-se.patch](patches/0002-c-client-ipc-import-a-duplicate-of-the-compositor-se.patch):
  imports a duplicate of the compositor semaphore's handle. Importing the handle itself made the semaphore's destroy
  close a stale fd, often one the compositor's Vulkan driver still used.
- **0003** [0003-c-main-let-targets-without-WSI-skip-VK_KHR_surface-a.patch](patches/0003-c-main-let-targets-without-WSI-skip-VK_KHR_surface-a.patch):
  a target that scans out by itself sets `comp_target_factory::no_wsi`, and the compositor no longer requires the
  surface and swapchain extensions, so it runs on a Vulkan driver built without WSI.
- **0004** [0004-u-rt_sched-real-time-priority-and-CPU-placement-by-t.patch](patches/0004-u-rt_sched-real-time-priority-and-CPU-placement-by-t.patch):
  one table gives the SCHED_FIFO priority and CPUs of each time-critical thread (compositor, watchdog, IMU reader,
  SLAM). `OQVR_SCHED_RT=0` leaves every thread at normal priority on all CPUs.
- **0005** [0005-u-pose_probe-the-IMU-state-behind-the-last-head-pose.patch](patches/0005-u-pose_probe-the-IMU-state-behind-the-last-head-pose.patch):
  a driver records how old its newest IMU sample was and how far it predicted the head pose; the target prints it
  next to the frame's timing, so late frames and IMU stalls can be told apart.
- **0006** [0006-u-panel_marks-process-wide-screen-space-marks-for-al.patch](patches/0006-u-panel_marks-process-wide-screen-space-marks-for-al.patch):
  process-wide screen-space marks: a driver publishes where each lens centre lands on the panel and a target draws
  them over every frame, to check the lens model.
- **0007** [0007-c-main-c-multi-follow-the-wearer-s-presence-STAGE-bo.patch](patches/0007-c-main-c-multi-follow-the-wearer-s-presence-STAGE-bo.patch):
  the multi compositor follows the wearer's presence: while the headset is not worn, every client is neither visible
  nor focused and nothing is composited. `OQVR_STAGE_BOUNDARY_M` gives the STAGE space bounds.
- **0008** [0008-render-c-util-time-the-layer-squashing-apart-from-th.patch](patches/0008-render-c-util-time-the-layer-squashing-apart-from-th.patch):
  a third timestamp splits the frame's GPU time into layer squashing and distortion. The clear of an empty frame is
  drawn when the target's render pass does not clear on load.
- **0009** [0009-vk-c-util-the-compositor-queue-s-priority-and-the-dr.patch](patches/0009-vk-c-util-the-compositor-queue-s-priority-and-the-dr.patch):
  `OQVR_COMP_QUEUE_PRIO=high|medium` picks the global priority of the compositor's queue (medium for an msm kernel
  whose priority mapping is upside down). The Vulkan driver's warnings and errors are printed, also in release
  builds (`OQVR_COMP_VK_DRIVER_LOG=0` turns it off).
- **0010** [0010-c-main-add-the-q2kms-target-for-the-Quest-2-panel-on.patch](patches/0010-c-main-add-the-q2kms-target-for-the-Quest-2-panel-on.patch):
  the q2kms target (`OQVR_KMS_ENABLE=1`): each frame is copied into linear dumb buffers of the display device and
  flipped with a plane-only commit, paced on the flip events' vblank timestamps. A watchdog gives the plane back to
  the console and ends the process on a stall (`OQVR_KMS_STALL_MS`).
- **0011** [0011-t-slam-raw-samples-and-a-reset.patch](patches/0011-t-slam-raw-samples-and-a-reset.patch):
  `t_slam_pop_samples` hands out the SLAM system's poses as they came out, with velocity and feature count;
  `t_slam_reset` asks the system to start over.
- **0012** [0012-t-constellation-device-priors-a-veto-and-a-search-wi.patch](patches/0012-t-constellation-device-priors-a-veto-and-a-search-wi.patch):
  the constellation tracker takes a device's pose prior and veto, can search with the device's up direction from its
  IMU within a time budget, keeps per-camera counts, no longer loses a sample that came in during a run, and matches
  blobs up to a size the device sets.
- **0013** [0013-t-constellation-candidate-poses-from-several-cameras.patch](patches/0013-t-constellation-candidate-poses-from-several-cameras.patch):
  candidate poses from blobs matched and triangulated across camera pairs, scored by reprojection into every camera,
  for a controller that shows three or four LEDs to each of two cameras.
- **0014** [0014-d-quest2-add-a-driver-for-the-Quest-2-running-Linux-.patch](patches/0014-d-quest2-add-a-driver-for-the-Quest-2-running-Linux-.patch):
  the quest2 driver, all through the mainline kernel's drivers (syncboss character devices, IIO, V4L2): the head
  (optics file, IPD detent, IMU orientation), the tracking cameras and Basalt SLAM, the Touch controllers (inputs,
  orientation, haptics, LED tracking), and the wearer's presence. Each file documents its switches at the top.
- **0015** [0015-t-common-add-the-quest2-builder.patch](patches/0015-t-common-add-the-quest2-builder.patch):
  the quest2 builder, selected with `OQVR_HMD_ENABLE=1`, never by probing; the controllers with `OQVR_CTRL_ENABLE=1`.
- **0016** [0016-doc-describe-the-quest2-driver-and-the-q2kms-target.patch](patches/0016-doc-describe-the-quest2-driver-and-the-q2kms-target.patch):
  adds `doc/quest2-native-linux.md`, which describes the driver, the target and the main switches.
- **0017** [0017-c-util-say-what-a-semaphore-s-fd-is-when-it-is-destr.patch](patches/0017-c-util-say-what-a-semaphore-s-fd-is-when-it-is-destr.patch):
  measurement: one line per destroyed compositor semaphore with the fd it closes and what that fd is.
- **0018** [0018-d-quest2-recording-switches-for-the-controllers-LED-.patch](patches/0018-d-quest2-recording-switches-for-the-controllers-LED-.patch):
  measurement: `OQVR_CAM_DUMP_SLOTS=led` records only the camera sets with the controllers' LED exposure;
  `OQVR_CTRL_IMU_DUMP` writes every controller IMU sample as CSV.
- **0019** [0019-c-main-u-pacing-pacing-experiments.patch](patches/0019-c-main-u-pacing-pacing-experiments.patch):
  pacing experiments: `OQVR_KMS_PACE_FIT`, `OQVR_KMS_FENCE_IDLE`, `OQVR_PACE_APP_RATES`, `OQVR_PACE_APP_RATE` and
  `OQVR_PACE_APP_PHASE`.
- **0020** [0020-c-main-q2kms-trace-CSV-and-a-test-stall.patch](patches/0020-c-main-q2kms-trace-CSV-and-a-test-stall.patch):
  measurement: `OQVR_KMS_TRACE_DUMP` writes the per-frame timeline as CSV; `OQVR_KMS_FAKE_STALL_S` tests the
  watchdog in fake mode.
- **0021** [0021-c-main-q2kms-zero-copy-and-UBWC-scanout-no-clear.patch](patches/0021-c-main-q2kms-zero-copy-and-UBWC-scanout-no-clear.patch):
  scanout experiments: `OQVR_KMS_ZERO_COPY`, `OQVR_KMS_UBWC` and `OQVR_KMS_NO_CLEAR`.
- **0022** [0022-c-main-q2kms-panel-marks-at-the-display-stream-s-spl.patch](patches/0022-c-main-q2kms-panel-marks-at-the-display-stream-s-spl.patch):
  measurement: `OQVR_KMS_PANEL_MARKS` draws lines where the display stream is split (DSI halves, compression slices).
- **0023** [0023-c-main-q2kms-panel-view.patch](patches/0023-c-main-q2kms-panel-view.patch):
  measurement: `OQVR_KMS_PANEL_VIEW` writes a scaled-down copy of the output image as PPM once a period.
- **0024** [0024-render-c-main-layer-path-experiments.patch](patches/0024-render-c-main-layer-path-experiments.patch):
  layer path experiments for the cost of composing several layers: `OQVR_COMP_DIRECT_LAYERS`,
  `OQVR_COMP_LAYER_MESH`, `OQVR_COMP_LAYER_SKIP`, `OQVR_COMP_NO_FAST_PATH` and their options.
- **0025** [0025-d-quest2-st-oxr-set-the-floor-from-a-controller-touc.patch](patches/0025-d-quest2-st-oxr-set-the-floor-from-a-controller-touc.patch):
  lets an application set the floor where a controller touches it (`XR_OQVR_set_floor`, used by the WiVRn client's
  "Set floor").
- **0026** [0026-d-quest2-follow-fast-swings-guard-large-realigns-rec.patch](patches/0026-d-quest2-follow-fast-swings-guard-large-realigns-rec.patch):
  keeps the controllers tracked through fast swings (the gates follow the accelerometer's prediction instead of a
  lagging straight-line fit) and guards against a wrong solution taking over the orientation (a large new alignment
  needs a longer run of poses that pass a flip test; a held hand gets the mirror test every 300 ms). Logs each new
  alignment, tilt fix and loss.
- **0027** [0027-d-quest2-ease-out-a-regained-hand-s-step-not-from-a-.patch](patches/0027-d-quest2-ease-out-a-regained-hand-s-step-not-from-a-.patch):
  keeps a regained hand on its moving track and fades out only the step from where it was last shown, over 150 ms.
- **0028** [0028-d-quest2-predict-the-controller-orientation-to-the-a.patch](patches/0028-d-quest2-predict-the-controller-orientation-to-the-a.patch):
  predicts the controller orientation from the gyro to the time the application asks for (at most
  `OQVR_CTRL_ORIENT_PREDICT_MS`, default 80; `OQVR_CTRL_ORIENT_PREDICT=0` turns it off).
- **0029** [0029-d-quest2-keep-every-haptic-pulse-lighter-short-ones-.patch](patches/0029-d-quest2-keep-every-haptic-pulse-lighter-short-ones-.patch):
  keeps every haptic pulse an application asks for (held through the spacing between writes, merged by the
  strongest), writes pulses shorter than the shortest one played at less drive, lets the hands take turns and counts
  requests against writes in the exit line.
- **0030** [0030-d-quest2-a-20-ms-gap-after-a-short-haptic-pulse-or-a.patch](patches/0030-d-quest2-a-20-ms-gap-after-a-short-haptic-pulse-or-a.patch):
  lets a short pulse or a stop be followed by the next write after 20 ms instead of 100 ms.
- **0031** [0031-u-rt_sched-leave-the-prime-core-free-utilisation-cla.patch](patches/0031-u-rt_sched-leave-the-prime-core-free-utilisation-cla.patch):
  the compositor leaves the prime core (CPU 7 stays free for other programs), and each real-time role gets a
  utilisation clamp on a kernel with `CONFIG_UCLAMP_TASK` (`OQVR_SCHED_UCLAMP=0` turns them off).
- **0032** [0032-u-rt_sched-core-plans-and-a-CPU-list-and-clamp-per-r.patch](patches/0032-u-rt_sched-core-plans-and-a-CPU-list-and-clamp-per-r.patch):
  `OQVR_CORE_PLAN=spread|prime|legacy` with per-role CPU lists and clamps (`OQVR_COMP_CPUS`, `OQVR_COMP_UCLAMP` and so
  on) changes the thread layout.
- **0033** [0033-c-main-q2kms-a-stalled-compositor-s-own-exit-status-.patch](patches/0033-c-main-q2kms-a-stalled-compositor-s-own-exit-status-.patch):
  gives a stalled compositor its own exit status (71 after a presented frame, 72 before any) and catches a stall
  before the first frame; places the render thread on the CPUs its list or the core plan names.
- **0034** [0034-c-main-q2kms-mark-the-first-presented-frame-in-a-fil.patch](patches/0034-c-main-q2kms-mark-the-first-presented-frame-in-a-fil.patch):
  marks the first presented frame in a file (`OQVR_KMS_FIRST_FRAME_FILE`), so a supervisor can tell a client that
  showed a frame from one that did not.
- **0035** [0035-d-quest2-end-a-haptic-pulse-merged-up-to-the-byte-al.patch](patches/0035-d-quest2-end-a-haptic-pulse-merged-up-to-the-byte-al.patch):
  ends a haptic pulse merged up to the byte already driven at its own end, so a burst of hits no longer holds the
  motor at full strength.
- **0036** [0036-d-quest2-learn-the-controller-gyro-bias-only-at-rest.patch](patches/0036-d-quest2-learn-the-controller-gyro-bias-only-at-rest.patch):
  the controller gyro bias is learnt only at rest, not from a slow turn.
- **0037** [0037-d-quest2-keep-the-controller-tilt-right-from-the-opt.patch](patches/0037-d-quest2-keep-the-controller-tilt-right-from-the-opt.patch):
  poses taken on a held track level the orientation (`OQVR_CTRL_6DOF_TILT_CHECK=0` turns this off with the tilt
  check), and an optical tilt fix may correct up to 90 degrees from a longer run.
- **0038** [0038-d-quest2-use-the-controller-s-factory-IMU-calibratio.patch](patches/0038-d-quest2-use-the-controller-s-factory-IMU-calibratio.patch):
  the controller orientation uses the controller's factory IMU calibration once it is loaded.
