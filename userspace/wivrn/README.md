# wivrn

The [WiVRn](https://github.com/WiVRn/WiVRn) streaming client on the headset, built as a native Linux OpenXR
application (not the Android APK). One process, `wivrn-client`, loads the Khronos OpenXR loader, which loads Monado's
in-process runtime from the [monado](../monado/README.md) bundle (quest2 driver, the q2kms panel target) on Turnip.
Video is decoded by the SM8250 video core through V4L2 (venus or iris, zero-copy DMA-buf into Vulkan) or, as a
fallback, by FFmpeg's software decoders on the CPU. Sound plays through ALSA.

`patches/` holds 28 patches on upstream WiVRn `ea57db02f4ad5cfcd7d05d5e6d29fdd17faacdfe` (v26.9-124)
([PATCHES.md](PATCHES.md), with the client switches each patch adds).

```
userspace/turnip/build.sh    # first: the Turnip bundle
userspace/monado/build.sh    # then: the Monado bundle
userspace/wivrn/build.sh     # -> userspace/wivrn/out/oqvr-wv.tar.xz, out/bundle/wv/
```

Needs `podman`, `git` and `curl`, and network access to snapshot.debian.org, ffmpeg.org and github.com: KTX-Software,
and WiVRn's own FetchContent sources (the OpenXR loader, libktx, Boost), which WiVRn pins by SHA256. Unless
`OQVR_BUILD_WIVRN_SRC` names a checkout that has the commit, it also fetches WiVRn's repository. The build exports
the upstream commit with `git archive`, applies `patches/series` with `git apply`, and cross-builds in the image and
Debian snapshot Turnip and Monado use ([shared switches](../README.md#building)). It stops if Debian's arm64 glibc
is not the Monado bundle's. `WIVRN_PATCHED` builds a commit that already has the series instead (see `build.sh`).

- WiVRn: `WIVRN_BUILD_CLIENT=ON`, server, dashboard and wivrnctl off, `WIVRN_USE_V4L2=ON`, `WIVRN_FFMPEG_FALLBACK=ON`,
  `WIVRN_USE_PIPEWIRE=OFF`, `WIVRN_USE_ALSA=ON` (no sound server on the headset); the OpenXR loader (1.1.59 or
  newer is required; Debian's is older), libktx and Boost (static, Boost.Locale without ICU) from WiVRn's pinned
  sources; OpenSSL, fontconfig, freetype, harfbuzz, curl and alsa-lib from Debian.
- FFmpeg 7.1.2: libavcodec with the H.264 and HEVC decoders and parsers only, libavutil, libswscale; no external
  libraries. The tarball's sha256 is checked in `in-container.sh`.
- `amixer` from Debian's alsa-utils and alsa-lib's configuration files, for the mixer setup of `oqvr-wv-run` and
  `oqvr-vol`.
- `oqvr-wv-decbench`, a software decode benchmark built against the same FFmpeg.
- The `ktx` tool that encodes the client's textures at build time, built for the host from KTX-Software 4.4.2 (the
  release WiVRn pins for libktx).

Glibc, libdrm, zlib, Turnip, the Vulkan loader, libstdc++, libgcc_s, Monado and `oqvr-cam-ctl` are copied from the
Monado bundle (`MONADO`, default `userspace/monado/out/bundle/monado`). The release uses the SLAM-enabled runtime
([slam](../slam/README.md)). The rest of the library closure comes from Debian arm64.

Bundle (the root image carries it at `/opt/oqvr/wv`; it runs from `/tmp/oqvr/wv`, a link the lobby makes):

```
wv/bin/wivrn-client              the client
wv/bin/oqvr-wv-run               starts it with the bundle's runtime, Vulkan loader and Turnip
wv/bin/oqvr-vol                  the playback volume while the client runs, in 3 dB steps
wv/bin/oqvr-cam-ctl              the driver's camera start and stop, from monado/
wv/bin/oqvr-wv-decbench          software decode benchmark
wv/bin/amixer                    sets the sound card's mixer
wv/lib/libopenxr_loader.so.1     the Khronos OpenXR loader (WiVRn's pinned FetchContent)
wv/lib/libavcodec.so.61 libavutil.so.59 libswscale.so.8   FFmpeg
wv/lib/libopenxr_monado.so libvulkan.so.1 libvulkan_freedreno.so ld-linux-aarch64.so.1 libc.so.6 libm.so.6
       libdrm.so.2 libz.so.1 libstdc++.so.6 libgcc_s.so.1   from monado/
wv/lib/...                       the rest of the closure (fontconfig, freetype, harfbuzz, curl, OpenSSL ...)
wv/share/openxr_monado.json turnip_icd.json   manifests with absolute paths under /tmp/oqvr/wv
wv/share/fonts.conf fonts/       fontconfig with DejaVu Sans only (the client asks for "Noto Sans"; any font serves)
wv/share/wivrn/assets share/locale   the client's textures, models and translations
wv/share/alsa/                   alsa-lib's configuration
wv/BUILD-INFO.txt SHA256SUMS
```

`lobby` is the root image's `/opt/oqvr/lobby`, which the bring-up starts. It links `/tmp/oqvr/wv` to the image's
bundle, copies the user's optics and proximity calibration into `/tmp/oqvr/cal`, reads the user's settings (sound,
microphone, vibration, proximity, PC address, controllers, 6DoF) and runs `oqvr-wv-run lobby`. It starts a new session after a crash. Its
header lists every setting.

## Running it

The client needs the optics file at `/tmp/oqvr/cal/optics.json` (see the Monado README) and the bundle at
`/tmp/oqvr/wv` (unpacked there, or linked as the lobby does; it writes nothing into it):

```
/tmp/oqvr/wv/bin/oqvr-wv-run lobby [SECONDS]          # the lobby on the panel; servers are discovered over mDNS
/tmp/oqvr/wv/bin/oqvr-wv-run connect HOST [SECONDS]   # stream from the WiVRn server at HOST (port 9757)
/tmp/oqvr/wv/bin/oqvr-wv-run decoders                 # the V4L2 video nodes the client can use
```

Pass the pairing PIN as `OQVR_WV_PIN=NNNNNN` (the server shows it), or start the server with `--no-encrypt` on a
trusted network. With the bring-up's pairing key in place a PC pairs once ([user guide](../../docs/user-guide.md#the-lobby-and-pairing)).
Config, keys and cache go to `/tmp/oqvr/wv-cache` (RAM). The stream settings are written to the client's config at
each start: `OQVR_WV_CODEC` (h265 by default, `h264` is the opt-out), `OQVR_WV_MBPS` and `OQVR_WV_HZ`.

Sound is off unless asked for. `OQVR_WV_AUDIO=speaker` or `headphone` sets the card's mixer for that output at
`OQVR_WV_VOLUME` dB (the speaker at most -4) and offers it to the server; `OQVR_WV_MIC=on` offers the microphone,
which the client opens only while the server uses it. `oqvr-vol up|down|set DB` changes the level while it runs.

Tracking is 3DoF from the IMU unless `OQVR_WV_SLAM=1`: head SLAM from the oqvr-slam add-on in `/tmp/oqvr/slam`, the
cameras through `/tmp/oqvr/oqvr-cam` and `oqvr-cam-ctl`, and the headset's tracking calibration in `/tmp/oqvr/tcal`.
`OQVR_CTRL_ENABLE=1` adds the controllers, and `OQVR_CTRL_6DOF=1` their LED tracker.

The streamed application's vibrations reach the controllers with `OQVR_CTRL_HAPTICS=1`. `OQVR_HAPTIC_MAX` and
`OQVR_HAPTIC_HANDS` limit them; the client's own hover pulse is off.

Without SECONDS the client runs until it is stopped: SIGTERM, SIGINT or SIGHUP end its session cleanly within 10 s.
With SECONDS a timer sends that SIGTERM. The display target's watchdog gives the console back and ends the process
when the compositor stalls. `oqvr-wv-run`'s header lists every switch it takes.
