# wivrn

The [WiVRn](https://github.com/WiVRn/WiVRn) streaming client on the headset, built as a native Linux OpenXR
application (not the Android APK). One process, `wivrn-client`, loads the Khronos OpenXR loader, which loads Monado's
in-process runtime from the [monado](../monado/README.md) bundle (quest2 driver, the q2kms panel target) on Turnip.
Video is decoded by the SM8250 video core through V4L2 (venus or iris, zero-copy DMA-buf into Vulkan) or, as a
fallback, by FFmpeg's software decoders on the CPU. Sound plays through ALSA.

`patches/` holds 27 patches on upstream WiVRn `ea57db02f4ad5cfcd7d05d5e6d29fdd17faacdfe` (v26.9-124); see
[PATCHES.md](PATCHES.md), which also lists the client's environment switches each patch adds.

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
