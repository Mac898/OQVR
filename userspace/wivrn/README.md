# wivrn

The [WiVRn](https://github.com/WiVRn/WiVRn) streaming client on the headset, built as a native Linux OpenXR
application (not the Android APK). One process, `wivrn-client`, loads the Khronos OpenXR loader, which loads Monado's
in-process runtime from the [monado](../monado/README.md) bundle (quest2 driver, the q2kms panel target) on Turnip.
Video is decoded by the SM8250 video core through V4L2 (venus or iris, zero-copy DMA-buf into Vulkan) or, as a
fallback, by FFmpeg's software decoders on the CPU. Sound plays through ALSA.

`patches/` is the series on upstream WiVRn `ea57db02f4ad5cfcd7d05d5e6d29fdd17faacdfe` (v26.9-124). Each patch's
message says why; the switches below are environment variables of the client.

| Patch | What it does |
|---|---|
| 0001 | V4L2 decoding on venus (the CAPTURE queue is set up after the first source change). `WIVRN_FFMPEG_FALLBACK` builds the FFmpeg decoder too and uses it for codecs no V4L2 decoder handles; `OQVR_STREAM_DECODER=v4l2\|ffmpeg` forces one; `OQVR_STREAM_FFMPEG_THREADS` (default 4). FFmpeg output goes through swscale's NEON converters. |
| 0002 | Runs on a minimal Linux system: only the locale facets the client uses, a clean exit on SIGTERM and SIGHUP (10 s at most), `OQVR_STREAM_WORKER_CPUS` for the worker threads, one spare timestamp query for lavapipe. |
| 0003 | The stream's frame rate given to the V4L2 decoder (`OQVR_STREAM_V4L2_FPS` overrides); frame timing statistics (`OQVR_STREAM_FRAME_STATS=<seconds>`, `OQVR_STREAM_FRAME_STATS_FILE`, `OQVR_STREAM_FRAME_CSV`). |
| 0004 | V4L2: a start the driver refuses for load is retried up to five times; no busy loop on `EPOLLERR`. |
| 0005 | IPv4 sockets when the kernel has no IPv6. |
| 0006 | Late and lost frames: a reorder window for late shards (`OQVR_STREAM_REORDER_MS`, default 80), a keyframe request after a loss (`OQVR_STREAM_KEYFRAME_REQUEST=0` turns it off), the last good picture held until the keyframe (`OQVR_STREAM_HOLD_MS`, default 500), a larger socket receive buffer. |
| 0007 | A decoder slower than the stream: `OQVR_STREAM_DECODE_BOUND_MS` skips a backlog to its newest keyframe, `OQVR_STREAM_DECODE_DEPTH` (default 8) limits the frames in the decoder, `OQVR_STREAM_DECODE_CEILING=1` lowers the bitrate to what the decoder manages. All off by default. |
| 0008 | Lobby render cost switches (`OQVR_LOBBY_ENV`, `_LAYERS`, `_SCALE`, `_GUI_SCALE`, `_GUI_CACHE`, `_STATS`); defaults are upstream's. |
| 0009 | ALSA audio backend (`WIVRN_USE_ALSA`, on in this build): `OQVR_AUDIO_SPEAKER_DEV`, `OQVR_AUDIO_MIC_DEV`, `OQVR_AUDIO_RATE`, `OQVR_AUDIO_PERIOD_MS`, `OQVR_AUDIO_PERIODS`, `OQVR_AUDIO_QUEUE_MS`; `OQVR_AUDIO_JIT=1` with `OQVR_AUDIO_FLOOR_MS`, `OQVR_AUDIO_GUARD_MS`, `OQVR_AUDIO_PREFILL_MS`, `OQVR_AUDIO_EDGE_MS`, `OQVR_AUDIO_EDGE_KEEP_MS`, `OQVR_AUDIO_IDLE_MS` (client/audio/alsa/audio.h documents each). |
| 0010 | A frame without a new picture submits the last stream layer again instead of going black (`OQVR_STREAM_REPEAT=submit\|render\|discard`, default submit off Android). |
| 0011 | Vibration limits: `OQVR_HAPTIC_MAX` (0..1), `OQVR_HAPTIC_HANDS` (left, right, both); vibrations stop when the stream loses focus or ends; `OQVR_HAPTIC_HOVER=0` turns off the GUI's hover pulse. |
| 0012 | Server: the head pose reports not-tracked when the headset does. |
| 0013 | Server: the PipeWire speaker sends from its own thread instead of PipeWire's real-time thread, asks a 256-frame latency (`OQVR_AUDIO_PW_QUANTUM`) and is not suspended while idle. |
| 0014 | Measurement aids, not needed to play: `OQVR_AUDIO_TONE=<Hz>` (a test sine instead of the stream), `OQVR_AUDIO_CHECK=<Hz>` (counts discontinuities in a sine from the server), a log line per gap in the stream. |
| 0015 | The stream scene is freed on the thread that made it: a decoder or network thread that holds its last reference at the end (as on SIGTERM) no longer aborts the client, and the stream ends before the OpenXR session. |
| 0016 | The pairing PIN is not logged. |
| 0017 | On a runtime with `XR_OQVR_set_floor` (this Monado), a "Set floor" button on the Tracking page: touch the floor with a controller and pull its trigger, and the runtime puts the floor there; the row shows the headset's height above it. |
| 0018 | The warning about a stream scene still referenced comes only from the exit's wait, not once per frame for a whole session. |
| 0019 | The "Set floor" messages say what happened and how to redo it, not the head's height at the touch (it stays in the log). |
| 0020 | Server: `keep-session` (configuration, default true) keeps the session while the headset is away (asleep, out of range), with or without applications; the headset reconnects to it. `false` is the earlier behaviour. |
| 0021 | Server: `default-audio-sink` (configuration, default true) makes the headset's speaker the session manager's default output while the headset is connected and puts the previous output back afterwards, unless the user picked another one meanwhile. |
| 0022 | Server: `WIVRN_PACER_PERCENTILE` (90..100, default 99; 99.5 before) sets the share of frames the pacer plans to have decoded before their display time; every 10 s the log has the planned lead and its parts. |
| 0023 | Server: the pacer's percentile counts the frames the headset passed over too, not only the ones it showed. |
| 0024 | `OQVR_STREAM_IMAGE_SLOTS` (2..8, default 5; 3 before) sets the decoded frames kept per stream, so a frame that waits for its display time is not replaced unseen; the statistics count `unshown_early=`. |
| 0025 | The per-frame CSV gains the coded size and a keyframe flag. |
| 0026 | `OQVR_HAPTIC_MAX` becomes a gain: each amplitude (at most 1) is scaled by it instead of clamped to it, so a lower strength keeps weak and strong vibrations apart. |
| 0027 | A server added by hand with autoconnect is connected to by itself (once each time the lobby gains focus), as an announced one is: a hand-added server is never announced, so its autoconnect did nothing. |

The server patches (0012, 0013, 0020-0023) apply to a WiVRn server built from the same commit; the headset build
leaves the server out.

```
userspace/turnip/build.sh    # first: the Turnip bundle
userspace/monado/build.sh    # then: the Monado bundle
userspace/wivrn/build.sh     # -> userspace/wivrn/out/wivrn.tar.xz, out/bundle/wivrn/
```

Needs `podman`, `git` and `curl`, and network access to snapshot.debian.org, ffmpeg.org, github.com (KTX-Software, and
WiVRn's own FetchContent sources: the OpenXR loader, libktx, Boost, all pinned by WiVRn with SHA256) and, unless
`OQVR_BUILD_WIVRN_SRC` names a checkout that has the commit, to WiVRn's repository. The build exports the upstream
commit with `git archive`, applies `patches/series` with `git apply`, and cross-builds for aarch64 in the same pinned
`debian:trixie` image as Turnip and Monado. Packages come from the Debian archive as it stood when the image was made
(`DEBIAN_SNAPSHOT`; `live` for the current mirrors). The build stops if Debian's arm64 glibc is not the Monado
bundle's.

- WiVRn: `WIVRN_BUILD_CLIENT=ON`, server, dashboard and wivrnctl off, `WIVRN_USE_V4L2=ON`, `WIVRN_FFMPEG_FALLBACK=ON`,
  `WIVRN_USE_PIPEWIRE=OFF`, `WIVRN_USE_ALSA=ON` (no sound server on the headset); the OpenXR loader (1.1.59 or
  newer is required; Debian's is older), libktx and Boost (static, Boost.Locale without ICU) from WiVRn's pinned
  sources; OpenSSL, fontconfig, freetype, harfbuzz, curl and alsa-lib from Debian.
- FFmpeg 7.1.2: libavcodec with the H.264 and HEVC decoders and parsers only, libavutil, libswscale; no external
  libraries. The tarball's sha256 is checked in `in-container.sh`.
- `amixer` from Debian's alsa-utils and alsa-lib's configuration files, for `wivrn-run`'s mixer setup.
- The `ktx` tool that encodes the client's textures at build time, built for the host from KTX-Software 4.4.2 (the
  release WiVRn pins for libktx).

Glibc, libdrm, zlib, Turnip, the Vulkan loader, libstdc++, libgcc_s, Monado and the two manifests are copied from the
Monado bundle after a check against its `SHA256SUMS`; the rest of the library closure comes from Debian arm64, which
must have the same glibc build. The build is reproducible in the same sense as Turnip's.

Bundle:

```
wivrn/bin/wivrn-client              the client
wivrn/bin/wivrn-run                 starts it with the bundle's runtime, Vulkan loader and Turnip
wivrn/bin/amixer                    sets the sound card's mixer
wivrn/lib/libopenxr_loader.so.1     the Khronos OpenXR loader (WiVRn's pinned FetchContent)
wivrn/lib/libavcodec.so.61 libavutil.so.59 libswscale.so.8   FFmpeg
wivrn/lib/libopenxr_monado.so libvulkan.so.1 libvulkan_freedreno.so ld-linux-aarch64.so.1 libc.so.6 libm.so.6
          libdrm.so.2 libz.so.1 libstdc++.so.6 libgcc_s.so.1   from monado/
wivrn/lib/...                       the rest of the closure (fontconfig, freetype, harfbuzz, curl, OpenSSL ...)
wivrn/share/openxr_monado.json turnip_icd.json   from monado/ (library paths relative to share/)
wivrn/share/fonts.conf fonts/       fontconfig with DejaVu Sans only (the client asks for "Noto Sans"; any font serves)
wivrn/share/wivrn/assets share/locale   the client's textures, models and translations
wivrn/share/alsa/                   alsa-lib's configuration
wivrn/BUILD-INFO.txt SHA256SUMS
```

## Running it

The client needs the same optics file as the Monado bundle (see its README). With the bundle unpacked anywhere
(it writes nothing into it):

```
wivrn/bin/wivrn-run OPTICS lobby [SECONDS]          # the lobby on the panel; servers are discovered over mDNS
wivrn/bin/wivrn-run OPTICS connect HOST [SECONDS]   # stream from the WiVRn server at HOST (IPv4, port 9757)
wivrn/bin/wivrn-run decoders                        # the V4L2 video nodes the client can use
```

Pass the pairing PIN as `OQVR_STREAM_PIN=NNNNNN` (the server shows it), or start the server with `--no-encrypt` on a
trusted network. Config, keys and cache go to `OQVR_STREAM_CACHE_DIR` (default `/tmp/oqvr/stream-cache`, RAM, so each
boot pairs anew). The stream settings (`OQVR_STREAM_CODEC`, `OQVR_STREAM_MBPS`, the refresh rate from
`OQVR_KMS_DIVISOR`) are written to the client's config at each start.

Sound is off unless asked for. `OQVR_AUDIO_OUT=speaker` or `headphone` sets the card's mixer for that output at
`OQVR_AUDIO_VOLUME` dB (the speaker at most -6) and offers it to the server; `OQVR_AUDIO_MIC=on` offers the
microphone, which the client opens only while the server uses it.

The streamed application's vibrations reach the controllers only through a runtime that drives their haptics.
`OQVR_HAPTIC_MAX` (a gain on every amplitude, 0..1) and `OQVR_HAPTIC_HANDS` limit them; the client's own hover
pulse is off.

Without SECONDS the client runs until it is stopped: SIGTERM, SIGINT or SIGHUP end its session cleanly within 10 s.
With SECONDS a timer sends that SIGTERM. The display target's watchdog gives the console back and ends the process
when the compositor stalls. `wivrn-run` lists every switch it takes.
