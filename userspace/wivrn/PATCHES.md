# wivrn patches

The series on upstream WiVRn `ea57db02f4ad5cfcd7d05d5e6d29fdd17faacdfe` (v26.9-124), applied in the order of
`patches/series` with `git apply` by `build.sh`. The patches are under GPL-3.0-or-later. Each patch's message says
why. The switches are environment variables of the client. The server patches apply to a WiVRn server built from the
same commit; the headset build leaves the server out.

- [0001](patches/0001-Decode-with-venus-through-V4L2-fall-back-to-FFmpeg.patch): V4L2 decoding on venus, with the CAPTURE queue set up after the first source change. `WIVRN_FFMPEG_FALLBACK` also builds the FFmpeg decoder for codecs no V4L2 decoder handles. `OQVR_STREAM_DECODER=v4l2|ffmpeg` forces one. `OQVR_STREAM_FFMPEG_THREADS` (default 4).
- [0002](patches/0002-Run-on-a-minimal-Linux-system.patch): runs on a minimal Linux system: only the locale facets the client uses, a clean exit on SIGTERM and SIGHUP within 10 s, `OQVR_STREAM_WORKER_CPUS` for the worker threads.
- [0003](patches/0003-Set-the-V4L2-frame-rate-add-frame-timing-statistics.patch): gives the V4L2 decoder the stream's frame rate (`OQVR_STREAM_V4L2_FPS` overrides). Frame timing statistics: `OQVR_STREAM_FRAME_STATS=<seconds>`, `OQVR_STREAM_FRAME_STATS_FILE`, `OQVR_STREAM_FRAME_CSV`.
- [0004](patches/0004-V4L2-retry-a-refused-start-do-not-spin-on-EPOLLERR.patch): a V4L2 start the driver refuses for load is retried up to five times. No busy loop on `EPOLLERR`.
- [0005](patches/0005-Fall-back-to-IPv4-when-the-kernel-has-no-IPv6.patch): IPv4 sockets when the kernel has no IPv6.
- [0006](patches/0006-Recover-from-late-and-lost-frames.patch): late and lost frames: a reorder window (`OQVR_STREAM_REORDER_MS`, default 80), a keyframe request after a loss (`OQVR_STREAM_KEYFRAME_REQUEST=0` turns it off), the last good picture held until the keyframe (`OQVR_STREAM_HOLD_MS`, default 500).
- [0007](patches/0007-Bound-the-decoder-backlog-cap-the-bitrate-at-decode-.patch): for a decoder slower than the stream, all off by default: `OQVR_STREAM_DECODE_BOUND_MS` skips a backlog to its newest keyframe, `OQVR_STREAM_DECODE_DEPTH` limits the frames in the decoder, `OQVR_STREAM_DECODE_CEILING=1` lowers the bitrate to what the decoder manages.
- [0008](patches/0008-Add-lobby-render-cost-switches.patch): lobby render cost switches (`OQVR_LOBBY_ENV`, `_LAYERS`, `_SCALE`, `_GUI_SCALE`, `_GUI_CACHE`, `_STATS`). The defaults are upstream's.
- [0009](patches/0009-Add-an-ALSA-audio-backend.patch): an ALSA audio backend (`WIVRN_USE_ALSA`, on in this build). Its switches (`OQVR_AUDIO_*`) are documented in `client/audio/alsa/audio.h`.
- [0010](patches/0010-Repeat-the-last-stream-layer-on-a-frame-without-a-ne.patch): a frame without a new picture submits the last stream layer again instead of going black (`OQVR_STREAM_REPEAT=submit|render|discard`).
- [0011](patches/0011-Limit-the-streamed-application-s-vibrations.patch): vibration limits `OQVR_HAPTIC_MAX` and `OQVR_HAPTIC_HANDS` (left, right, both). Vibrations stop when the stream loses focus or ends. `OQVR_HAPTIC_HOVER=0` turns off the GUI's hover pulse.
- [0012](patches/0012-server-Report-the-head-pose-as-not-tracked-when-the-.patch): server: the head pose reports not-tracked when the headset does.
- [0013](patches/0013-server-Send-PipeWire-speaker-data-off-the-real-time-.patch): server: the PipeWire speaker sends from its own thread, asks a 256-frame latency (`OQVR_AUDIO_PW_QUANTUM`) and is not suspended while idle.
- [0014](patches/0014-ALSA-measurement-aids-for-the-speaker-path.patch): measurement: `OQVR_AUDIO_TONE=<Hz>` plays a test sine, `OQVR_AUDIO_CHECK=<Hz>` counts discontinuities in a sine from the server, and each gap in the stream is logged.
- [0015](patches/0015-client-Free-the-stream-scene-on-the-thread-that-crea.patch): the stream scene is freed on the thread that made it, so a decoder or network thread holding the last reference at exit no longer aborts the client.
- [0016](patches/0016-client-Do-not-log-the-pairing-PIN.patch): the pairing PIN is not logged.
- [0017](patches/0017-client-Set-the-floor-by-touching-it-with-a-controlle.patch): a "Set floor" button on the Tracking page, on a runtime with `XR_OQVR_set_floor`: touch the floor with a controller and pull its trigger.
- [0018](patches/0018-client-Warn-about-a-referenced-stream-scene-only-aft.patch): the warning about a stream scene still referenced comes only from the exit's wait, not once per frame.
- [0019](patches/0019-client-Reword-the-Set-floor-messages.patch): the "Set floor" messages say what happened and how to redo it.
- [0020](patches/0020-server-Keep-the-session-while-the-headset-is-away.patch): server: `keep-session` (configuration, default true) keeps the session while the headset is away, and the headset reconnects to it.
- [0021](patches/0021-server-Make-the-headset-s-speaker-the-default-output.patch): server: `default-audio-sink` (configuration, default true) makes the headset's speaker the default output while it is connected, then puts the previous output back.
- [0022](patches/0022-server-Make-the-pacer-s-display-time-percentile-a-se.patch): server: `WIVRN_PACER_PERCENTILE` (90..100, default 99; upstream 99.5) sets the share of frames the pacer plans to have decoded before their display time.
- [0023](patches/0023-server-Count-the-frames-the-headset-passed-over-in-t.patch): server: the pacer's percentile counts the frames the headset passed over too.
- [0024](patches/0024-client-Keep-five-decoded-frames-per-stream.patch): `OQVR_STREAM_IMAGE_SLOTS` (2..8, default 5; upstream 3) sets the decoded frames kept per stream, so a frame waiting for its display time is not replaced unseen.
- [0025](patches/0025-client-Add-the-coded-size-and-keyframe-flag-to-the-f.patch): the per-frame CSV gains the coded size and a keyframe flag.
- [0026](patches/0026-client-Make-the-vibration-strength-a-gain-not-a-cap.patch): `OQVR_HAPTIC_MAX` scales each amplitude instead of clamping it, so a lower strength keeps weak and strong vibrations apart.
- [0027](patches/0027-client-Connect-by-itself-to-a-server-added-by-hand.patch): a server added by hand with autoconnect is connected to by itself, as an announced one is.
- [0028](patches/0028-client-Retry-a-server-added-by-hand-until-it-answers.patch): a hand-added server that refused an automatic try is tried again every 5 s while nothing is connected. Closing the connection window or cancelling the PIN stops the retries.
- [0029](patches/0029-client-OQVR_STREAM_DECODE_FILTER-linear-filters-the-.patch): `OQVR_STREAM_DECODE_FILTER=linear` filters the decoded picture and reconstructs its chroma linearly (default: nearest, as before).
