# monado patches

The series on upstream Monado `36a2284cc7b110bd010b2b7f7dc14b8cc2b6aaf1`, applied in the order of `patches/series`
with `git apply` by `build.sh`. The patches are under BSL-1.0, Monado's licence ([patches/LICENSE](patches/LICENSE)).
0017-0024 add measurement and experiment switches that change nothing while unset.

- [0001](patches/0001-render-draw-the-distortion-mesh-without-back-face-cu.patch): draws the distortion mesh without back-face culling. A panel mounted rotated mirrors the view, which culled the whole mesh.
- [0002](patches/0002-c-client-ipc-import-a-duplicate-of-the-compositor-se.patch): imports a duplicate of the compositor semaphore's handle, so its destroy no longer closes an fd the Vulkan driver may still use.
- [0003](patches/0003-c-main-let-targets-without-WSI-skip-VK_KHR_surface-a.patch): a target that scans out by itself sets `comp_target_factory::no_wsi`, and the compositor then runs on a Vulkan driver built without WSI.
- [0004](patches/0004-u-rt_sched-real-time-priority-and-CPU-placement-by-t.patch): one table gives the SCHED_FIFO priority and CPUs of each time-critical thread. `OQVR_SCHED_RT=0` leaves every thread at normal priority on all CPUs.
- [0005](patches/0005-u-pose_probe-the-IMU-state-behind-the-last-head-pose.patch): the target prints the age of the driver's newest IMU sample and its prediction span next to each frame's timing.
- [0006](patches/0006-u-panel_marks-process-wide-screen-space-marks-for-al.patch): process-wide screen-space marks: the driver publishes where each lens centre lands on the panel and the target draws them.
- [0007](patches/0007-c-main-c-multi-follow-the-wearer-s-presence-STAGE-bo.patch): the multi compositor hides every client while the headset is not worn. `OQVR_STAGE_BOUNDARY_M` gives the STAGE space bounds.
- [0008](patches/0008-render-c-util-time-the-layer-squashing-apart-from-th.patch): times layer squashing apart from distortion, and draws the clear of an empty frame when the render pass does not clear on load.
- [0009](patches/0009-vk-c-util-the-compositor-queue-s-priority-and-the-dr.patch): `OQVR_COMP_QUEUE_PRIO=high|medium` picks the compositor queue's global priority (medium for an msm kernel whose priority mapping is upside down). The Vulkan driver's warnings and errors are printed (`OQVR_COMP_VK_DRIVER_LOG=0` turns this off).
- [0010](patches/0010-c-main-add-the-q2kms-target-for-the-Quest-2-panel-on.patch): the q2kms target (`OQVR_KMS_ENABLE=1`): plane-only flips of linear dumb buffers, paced on the vblank timestamps, with a stall watchdog (`OQVR_KMS_STALL_MS`).
- [0011](patches/0011-t-slam-raw-samples-and-a-reset.patch): `t_slam_pop_samples` hands out the SLAM system's raw poses. `t_slam_reset` asks it to start over.
- [0012](patches/0012-t-constellation-device-priors-a-veto-and-a-search-wi.patch): the constellation tracker takes a device's pose prior and veto, searches with the IMU's up direction within a time budget, and matches blobs up to a size the device sets.
- [0013](patches/0013-t-constellation-candidate-poses-from-several-cameras.patch): candidate poses from blobs triangulated across camera pairs, scored by reprojection into every camera.
- [0014](patches/0014-d-quest2-add-a-driver-for-the-Quest-2-running-Linux-.patch): the quest2 driver, through the mainline kernel's syncboss, IIO and V4L2 devices: head, cameras and Basalt SLAM, Touch controllers, wearer's presence. Each file documents its switches at the top.
- [0015](patches/0015-t-common-add-the-quest2-builder.patch): the quest2 builder, selected with `OQVR_HMD_ENABLE=1`, never by probing. The controllers need `OQVR_CTRL_ENABLE=1`.
- [0016](patches/0016-doc-describe-the-quest2-driver-and-the-q2kms-target.patch): adds `doc/quest2-native-linux.md`: the driver, the target and the main switches.
- [0017](patches/0017-c-util-say-what-a-semaphore-s-fd-is-when-it-is-destr.patch): measurement: one line per destroyed compositor semaphore, naming the fd it closes.
- [0018](patches/0018-d-quest2-recording-switches-for-the-controllers-LED-.patch): measurement: `OQVR_CAM_DUMP_SLOTS=led` and `OQVR_CTRL_IMU_DUMP` record the LED camera frames and the controller IMU samples.
- [0019](patches/0019-c-main-u-pacing-pacing-experiments.patch): pacing experiments: `OQVR_KMS_PACE_FIT`, `OQVR_KMS_FENCE_IDLE`, `OQVR_PACE_APP_RATES`, `OQVR_PACE_APP_RATE`, `OQVR_PACE_APP_PHASE`.
- [0020](patches/0020-c-main-q2kms-trace-CSV-and-a-test-stall.patch): measurement: `OQVR_KMS_TRACE_DUMP` writes the per-frame timeline as CSV. `OQVR_KMS_FAKE_STALL_S` tests the watchdog.
- [0021](patches/0021-c-main-q2kms-zero-copy-and-UBWC-scanout-no-clear.patch): scanout experiments: `OQVR_KMS_ZERO_COPY`, `OQVR_KMS_UBWC`, `OQVR_KMS_NO_CLEAR`.
- [0022](patches/0022-c-main-q2kms-panel-marks-at-the-display-stream-s-spl.patch): measurement: `OQVR_KMS_PANEL_MARKS` draws lines where the display stream is split (DSI halves, compression slices).
- [0023](patches/0023-c-main-q2kms-panel-view.patch): measurement: `OQVR_KMS_PANEL_VIEW` writes a scaled-down copy of the output image as PPM once a period.
- [0024](patches/0024-render-c-main-layer-path-experiments.patch): layer path experiments: `OQVR_COMP_DIRECT_LAYERS`, `OQVR_COMP_LAYER_MESH`, `OQVR_COMP_LAYER_SKIP`, `OQVR_COMP_NO_FAST_PATH`.
- [0025](patches/0025-d-quest2-st-oxr-set-the-floor-from-a-controller-touc.patch): `XR_OQVR_set_floor`: an application sets the floor where a controller touches it (the WiVRn client's "Set floor").
- [0026](patches/0026-d-quest2-follow-fast-swings-guard-large-realigns-rec.patch): keeps the controllers tracked through fast swings, and makes a large new alignment pass a longer run and a flip test.
- [0027](patches/0027-d-quest2-ease-out-a-regained-hand-s-step-not-from-a-.patch): a regained hand stays on its moving track. Only the step from where it was last shown fades out, over 150 ms.
- [0028](patches/0028-d-quest2-predict-the-controller-orientation-to-the-a.patch): predicts the controller orientation from the gyro to the asked time (`OQVR_CTRL_ORIENT_PREDICT_MS`, default 80; `OQVR_CTRL_ORIENT_PREDICT=0` turns it off).
- [0029](patches/0029-d-quest2-keep-every-haptic-pulse-lighter-short-ones-.patch): keeps every haptic pulse an application asks for, plays very short ones at less drive, and lets the hands take turns.
- [0030](patches/0030-d-quest2-a-20-ms-gap-after-a-short-haptic-pulse-or-a.patch): a short haptic pulse or a stop can be followed by the next write after 20 ms instead of 100 ms.
- [0031](patches/0031-u-rt_sched-leave-the-prime-core-free-utilisation-cla.patch): the compositor leaves CPU 7 free. Each real-time role gets a utilisation clamp with `CONFIG_UCLAMP_TASK` (`OQVR_SCHED_UCLAMP=0` turns them off).
- [0032](patches/0032-u-rt_sched-core-plans-and-a-CPU-list-and-clamp-per-r.patch): `OQVR_CORE_PLAN=spread|prime|legacy`, with per-role CPU lists and clamps (`OQVR_COMP_CPUS`, `OQVR_COMP_UCLAMP`, ...).
- [0033](patches/0033-c-main-q2kms-a-stalled-compositor-s-own-exit-status-.patch): a stalled compositor exits 71 after a presented frame and 72 before any. The render thread follows its CPU list or the core plan.
- [0034](patches/0034-c-main-q2kms-mark-the-first-presented-frame-in-a-fil.patch): `OQVR_KMS_FIRST_FRAME_FILE` marks the first presented frame in a file, for a supervisor.
- [0035](patches/0035-d-quest2-end-a-haptic-pulse-merged-up-to-the-byte-al.patch): a merged haptic pulse ends at the strength already driven, so a burst of hits no longer holds the motor at full.
- [0036](patches/0036-d-quest2-learn-the-controller-gyro-bias-only-at-rest.patch): the controller gyro bias is learnt only at rest, not from a slow turn.
- [0037](patches/0037-d-quest2-keep-the-controller-tilt-right-from-the-opt.patch): poses on a held track level the controller's orientation (`OQVR_CTRL_6DOF_TILT_CHECK=0` turns this off). An optical tilt fix may correct up to 90 degrees.
- [0038](patches/0038-d-quest2-use-the-controller-s-factory-IMU-calibratio.patch): the controller orientation uses the controller's factory IMU calibration once it is loaded.
- [0039](patches/0039-t-constellation-depth-scaled-pairing-gate-in-the-joi.patch): the joint search can scale its pairing gate with depth, and blobwatch can split a saturated blob; both are off by default.
- [0040](patches/0040-d-quest2-near-field-lines-by-distance-losses-by-dist.patch): near-field line counts and losses are logged by distance; `OQVR_CTRL_6DOF_DEPTH_GATE` and `OQVR_CTRL_6DOF_SAT_SPLIT` turn on 0039's two changes.
- [0041](patches/0041-t-constellation-seed-the-wide-gates-only-bring-the-p.patch): the seed's wide gates only bring a pose in; the refined pose pairs at the fixed gate.
- [0042](patches/0042-d-quest2-OQVR_HMD_VIEW_IPD_MM-sets-the-views-eye-sep.patch): `OQVR_HMD_VIEW_IPD_MM` sets the views' eye separation apart from the lens model.
- [0043](patches/0043-a-render-OQVR_COMP_FAST_AA-takes-2x2-taps-where-the-.patch): `OQVR_COMP_FAST_AA` takes 2x2 taps where the distortion minifies a projection layer.
- [0044](patches/0044-ipc-pass-XR_OQVR_set_floor-to-the-service.patch): `XR_OQVR_set_floor` reaches the service when the runtime is an IPC client.
- [0045](patches/0045-st-oxr-c-main-place-the-render-thread-from-the-appli.patch): the render thread is placed from the application's process, so `OQVR_RENDER_CPUS` and the core plan apply in the service too.
- [0046](patches/0046-doc-running-the-quest2-driver-in-monado-service.patch): documents running the quest2 driver in `monado-service`.
- [0047](patches/0047-st-steamvr_drv-add-an-IPC-client-driver-with-driver-.patch): `driver_monado_ipc`: a SteamVR driver that is an IPC client of `monado-service`, with driver direct mode (SteamVR renders into the service's swapchains). Not yet run against SteamVR.
- [0048](patches/0048-u-system_menu-c-multi-a-system-menu-that-takes-the-f.patch): a system menu state: while it is open, every application session that is not an overlay goes from focused to visible, so the application pauses. A link to the menu daemon's socket (`OQVR_MENU_SOCK`) carries the state both ways.
- [0049](patches/0049-d-quest2-the-right-Meta-button-belongs-to-the-runtim.patch): the right Meta button belongs to the runtime (`OQVR_SYSTEM_BUTTON=runtime`, the default): a short press opens or closes the system menu and the hold recentres; `app` gives the click to the application as before.
