# wivrn patches

The series on upstream WiVRn `ea57db02f4ad5cfcd7d05d5e6d29fdd17faacdfe` (v26.9-124), applied in the order of
`patches/series` with `git apply` by `build.sh`. The patches are under GPL-3.0-or-later. Each patch's
message says why; the switches are environment variables of the client.

The server patches (0012, 0013, 0020-0023) apply to a WiVRn server built from the same commit; the headset build
leaves the server out.

- **0001** [0001-Decode-with-venus-through-V4L2-fall-back-to-FFmpeg.patch](patches/0001-Decode-with-venus-through-V4L2-fall-back-to-FFmpeg.patch):
  V4L2 decoding on venus (the CAPTURE queue is set up after the first source change). `WIVRN_FFMPEG_FALLBACK` builds
  the FFmpeg decoder too and uses it for codecs no V4L2 decoder handles; `OQVR_STREAM_DECODER=v4l2|ffmpeg` forces one;
  `OQVR_STREAM_FFMPEG_THREADS` (default 4). FFmpeg output goes through swscale's NEON converters.
- **0002** [0002-Run-on-a-minimal-Linux-system.patch](patches/0002-Run-on-a-minimal-Linux-system.patch):
  Runs on a minimal Linux system: only the locale facets the client uses, a clean exit on SIGTERM and SIGHUP (10 s at
  most), `OQVR_STREAM_WORKER_CPUS` for the worker threads, one spare timestamp query for lavapipe.
- **0003** [0003-Set-the-V4L2-frame-rate-add-frame-timing-statistics.patch](patches/0003-Set-the-V4L2-frame-rate-add-frame-timing-statistics.patch):
  The stream's frame rate given to the V4L2 decoder (`OQVR_STREAM_V4L2_FPS` overrides); frame timing statistics
  (`OQVR_STREAM_FRAME_STATS=<seconds>`, `OQVR_STREAM_FRAME_STATS_FILE`, `OQVR_STREAM_FRAME_CSV`).
- **0004** [0004-V4L2-retry-a-refused-start-do-not-spin-on-EPOLLERR.patch](patches/0004-V4L2-retry-a-refused-start-do-not-spin-on-EPOLLERR.patch):
  V4L2: a start the driver refuses for load is retried up to five times; no busy loop on `EPOLLERR`.
- **0005** [0005-Fall-back-to-IPv4-when-the-kernel-has-no-IPv6.patch](patches/0005-Fall-back-to-IPv4-when-the-kernel-has-no-IPv6.patch):
  IPv4 sockets when the kernel has no IPv6.
- **0006** [0006-Recover-from-late-and-lost-frames.patch](patches/0006-Recover-from-late-and-lost-frames.patch):
  Late and lost frames: a reorder window for late shards (`OQVR_STREAM_REORDER_MS`, default 80), a keyframe request
  after a loss (`OQVR_STREAM_KEYFRAME_REQUEST=0` turns it off), the last good picture held until the keyframe
  (`OQVR_STREAM_HOLD_MS`, default 500), a larger socket receive buffer.
- **0007** [0007-Bound-the-decoder-backlog-cap-the-bitrate-at-decode-.patch](patches/0007-Bound-the-decoder-backlog-cap-the-bitrate-at-decode-.patch):
  A decoder slower than the stream: `OQVR_STREAM_DECODE_BOUND_MS` skips a backlog to its newest keyframe,
  `OQVR_STREAM_DECODE_DEPTH` (default 8) limits the frames in the decoder, `OQVR_STREAM_DECODE_CEILING=1` lowers the
  bitrate to what the decoder manages. All off by default.
- **0008** [0008-Add-lobby-render-cost-switches.patch](patches/0008-Add-lobby-render-cost-switches.patch):
  Lobby render cost switches (`OQVR_LOBBY_ENV`, `_LAYERS`, `_SCALE`, `_GUI_SCALE`, `_GUI_CACHE`, `_STATS`); defaults
  are upstream's.
- **0009** [0009-Add-an-ALSA-audio-backend.patch](patches/0009-Add-an-ALSA-audio-backend.patch):
  ALSA audio backend (`WIVRN_USE_ALSA`, on in this build): `OQVR_AUDIO_SPEAKER_DEV`, `OQVR_AUDIO_MIC_DEV`,
  `OQVR_AUDIO_RATE`, `OQVR_AUDIO_PERIOD_MS`, `OQVR_AUDIO_PERIODS`, `OQVR_AUDIO_QUEUE_MS`; `OQVR_AUDIO_JIT=1` with
  `OQVR_AUDIO_FLOOR_MS`, `OQVR_AUDIO_GUARD_MS`, `OQVR_AUDIO_PREFILL_MS`, `OQVR_AUDIO_EDGE_MS`,
  `OQVR_AUDIO_EDGE_KEEP_MS`, `OQVR_AUDIO_IDLE_MS` (client/audio/alsa/audio.h documents each).
- **0010** [0010-Repeat-the-last-stream-layer-on-a-frame-without-a-ne.patch](patches/0010-Repeat-the-last-stream-layer-on-a-frame-without-a-ne.patch):
  A frame without a new picture submits the last stream layer again instead of going black
  (`OQVR_STREAM_REPEAT=submit|render|discard`, default submit off Android).
- **0011** [0011-Limit-the-streamed-application-s-vibrations.patch](patches/0011-Limit-the-streamed-application-s-vibrations.patch):
  Vibration limits: `OQVR_HAPTIC_MAX` (0..1), `OQVR_HAPTIC_HANDS` (left, right, both); vibrations stop when the stream
  loses focus or ends; `OQVR_HAPTIC_HOVER=0` turns off the GUI's hover pulse.
- **0012** [0012-server-Report-the-head-pose-as-not-tracked-when-the-.patch](patches/0012-server-Report-the-head-pose-as-not-tracked-when-the-.patch):
  Server: the head pose reports not-tracked when the headset does.
- **0013** [0013-server-Send-PipeWire-speaker-data-off-the-real-time-.patch](patches/0013-server-Send-PipeWire-speaker-data-off-the-real-time-.patch):
  Server: the PipeWire speaker sends from its own thread instead of PipeWire's real-time thread, asks a 256-frame
  latency (`OQVR_AUDIO_PW_QUANTUM`) and is not suspended while idle.
- **0014** [0014-ALSA-measurement-aids-for-the-speaker-path.patch](patches/0014-ALSA-measurement-aids-for-the-speaker-path.patch):
  Measurement aids, not needed to play: `OQVR_AUDIO_TONE=<Hz>` (a test sine instead of the stream),
  `OQVR_AUDIO_CHECK=<Hz>` (counts discontinuities in a sine from the server), a log line per gap in the stream.
- **0015** [0015-client-Free-the-stream-scene-on-the-thread-that-crea.patch](patches/0015-client-Free-the-stream-scene-on-the-thread-that-crea.patch):
  The stream scene is freed on the thread that made it: a decoder or network thread that holds its last reference at
  the end (as on SIGTERM) no longer aborts the client, and the stream ends before the OpenXR session.
- **0016** [0016-client-Do-not-log-the-pairing-PIN.patch](patches/0016-client-Do-not-log-the-pairing-PIN.patch):
  The pairing PIN is not logged.
- **0017** [0017-client-Set-the-floor-by-touching-it-with-a-controlle.patch](patches/0017-client-Set-the-floor-by-touching-it-with-a-controlle.patch):
  On a runtime with `XR_OQVR_set_floor` (this Monado), a "Set floor" button on the Tracking page: touch the floor with
  a controller and pull its trigger, and the runtime puts the floor there; the row shows the headset's height above
  it.
- **0018** [0018-client-Warn-about-a-referenced-stream-scene-only-aft.patch](patches/0018-client-Warn-about-a-referenced-stream-scene-only-aft.patch):
  The warning about a stream scene still referenced comes only from the exit's wait, not once per frame for a whole
  session.
- **0019** [0019-client-Reword-the-Set-floor-messages.patch](patches/0019-client-Reword-the-Set-floor-messages.patch):
  The "Set floor" messages say what happened and how to redo it, not the head's height at the touch (it stays in the
  log).
- **0020** [0020-server-Keep-the-session-while-the-headset-is-away.patch](patches/0020-server-Keep-the-session-while-the-headset-is-away.patch):
  Server: `keep-session` (configuration, default true) keeps the session while the headset is away (asleep, out of
  range), with or without applications; the headset reconnects to it. `false` is the earlier behaviour.
- **0021** [0021-server-Make-the-headset-s-speaker-the-default-output.patch](patches/0021-server-Make-the-headset-s-speaker-the-default-output.patch):
  Server: `default-audio-sink` (configuration, default true) makes the headset's speaker the session manager's default
  output while the headset is connected and puts the previous output back afterwards, unless the user picked another
  one meanwhile.
- **0022** [0022-server-Make-the-pacer-s-display-time-percentile-a-se.patch](patches/0022-server-Make-the-pacer-s-display-time-percentile-a-se.patch):
  Server: `WIVRN_PACER_PERCENTILE` (90..100, default 99; 99.5 before) sets the share of frames the pacer plans to have
  decoded before their display time; every 10 s the log has the planned lead and its parts.
- **0023** [0023-server-Count-the-frames-the-headset-passed-over-in-t.patch](patches/0023-server-Count-the-frames-the-headset-passed-over-in-t.patch):
  Server: the pacer's percentile counts the frames the headset passed over too, not only the ones it showed.
- **0024** [0024-client-Keep-five-decoded-frames-per-stream.patch](patches/0024-client-Keep-five-decoded-frames-per-stream.patch):
  `OQVR_STREAM_IMAGE_SLOTS` (2..8, default 5; 3 before) sets the decoded frames kept per stream, so a frame that waits
  for its display time is not replaced unseen; the statistics count `unshown_early=`.
- **0025** [0025-client-Add-the-coded-size-and-keyframe-flag-to-the-f.patch](patches/0025-client-Add-the-coded-size-and-keyframe-flag-to-the-f.patch):
  The per-frame CSV gains the coded size and a keyframe flag.
- **0026** [0026-client-Make-the-vibration-strength-a-gain-not-a-cap.patch](patches/0026-client-Make-the-vibration-strength-a-gain-not-a-cap.patch):
  `OQVR_HAPTIC_MAX` becomes a gain: each amplitude (at most 1) is scaled by it instead of clamped to it, so a lower
  strength keeps weak and strong vibrations apart.
- **0027** [0027-client-Connect-by-itself-to-a-server-added-by-hand.patch](patches/0027-client-Connect-by-itself-to-a-server-added-by-hand.patch):
  A server added by hand with autoconnect is connected to by itself (once each time the lobby gains focus), as an
  announced one is: a hand-added server is never announced, so its autoconnect did nothing.
- **0028** [0028-client-Retry-a-server-added-by-hand-until-it-answers.patch](patches/0028-client-Retry-a-server-added-by-hand-until-it-answers.patch):
  After an automatic try that such a server refused, it is tried again every 5 s while nothing is connected (no
  window unless it asks for the PIN; one log line per change, the tries at debug level). Closing the connection
  window or cancelling the PIN stops the retries.
